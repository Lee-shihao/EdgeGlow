#include "shared_state.h"

#include "camera_mf.h"
#include "config.h"
#include "debug_dump.h"
#include "donation_window.h"
#include "fatigue_fsm.h"
#include "fatigue_state.h"
#include "inference.h"
#include "logger/logger.h"
#include "localization.h"
#include "overlay_win32.h"
#include "overlay_math.h"
#include "preview_window.h"
#include "resource.h"
#include "sample_policy.h"
#include "calibration.h"
#include "reminder_policy.h"
#include "camera_geometry.h"
#include "status_window.h"
#include "tray_win32.h"
#include "version.h"
#include "work_stats.h"

#include <objbase.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <process.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>

using namespace Gdiplus;

namespace {

const wchar_t* kWindowClass = L"EdgeGlowMainWindow";
const wchar_t* kInstanceMutexName = L"Local\\EdgeGlow.SingleInstance";
const UINT kStatusMessage = WM_APP + 2;
const UINT_PTR kAnimationTimer = 2001;
const DWORD kWorkerExitTimeoutMs = 5000;
const ULONGLONG kFullscreenLogIntervalMs = 5000;

struct InstanceMutexGuard {
    HANDLE handle = nullptr;
    ~InstanceMutexGuard()
    {
        if (handle != nullptr) {
            (void)CloseHandle(handle);
        }
    }
};

// 使用高分辨率单调时钟计时：GetTickCount64 的 ~15.6ms 粒度会把 15ms 级推理测成 0ms。
double SteadyNowMs()
{
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

// 距离最近一次键盘/鼠标输入的毫秒数（用于自适应降频；失败返回 0）。
unsigned long GetInputIdleMs()
{
    LASTINPUTINFO info = {};
    info.cbSize = sizeof(info);
    if (!GetLastInputInfo(&info)) {
        return 0;
    }
    return static_cast<unsigned long>(GetTickCount() - info.dwTime);
}

bool ActivateExistingInstance()
{
    HWND existing = FindWindowW(kWindowClass, nullptr);
    if (existing == nullptr) {
        return false;
    }
    DWORD pid = 0;
    (void)GetWindowThreadProcessId(existing, &pid);
    if (pid != 0) {
        (void)AllowSetForegroundWindow(pid);
    }
    return PostMessageW(existing, EG_SHOW_PANEL_MESSAGE, 0, 0) != FALSE;
}

SharedState g_state;
HWND g_hwnd = nullptr;
HINSTANCE g_hinstance = nullptr;
HANDLE g_workerThread = nullptr;
HANDLE g_stopEvent = nullptr;
UINT_PTR g_animationTimerId = 0;
ULONG_PTR g_gdiplusToken = 0;
alignas(32) uint8_t g_frame_rgb[192 * 192 * 3] = {};
bool g_overlayAvailable = false;
ULONGLONG g_lastFullscreenLogTick = 0;

void SetLastErrorTelemetry(SharedState* state, unsigned long code, const wchar_t* message)
{
    AcquireSRWLockExclusive(&state->telemetry_lock);
    state->telemetry.last_error_code = code;
    wcsncpy(state->telemetry.last_error, message != nullptr ? message : L"", 159);
    state->telemetry.last_error[159] = L'\0';
    ReleaseSRWLockExclusive(&state->telemetry_lock);
}

void UpdateOverlayTelemetry(SharedState* state, float elapsedMs, bool visible,
                            bool suppressed, int monitorCount)
{
    AcquireSRWLockExclusive(&state->telemetry_lock);
    state->telemetry.overlay_ms = elapsedMs;
    state->telemetry.overlay_visible = visible;
    state->telemetry.overlay_last_ok = Overlay_LastRenderSucceeded();
    state->telemetry.fullscreen_suppressed = suppressed;
    state->telemetry.overlay_monitor_count = monitorCount;
    if (!state->telemetry.overlay_last_ok) {
        state->telemetry.last_error_code = ERROR_GEN_FAILURE;
        wcsncpy(state->telemetry.last_error, L"Overlay UpdateLayeredWindow failed", 159);
        state->telemetry.last_error[159] = L'\0';
    }
    ReleaseSRWLockExclusive(&state->telemetry_lock);
}

const wchar_t* PresenceText(PresenceState state)
{
    return state == PRESENCE_PRESENT ? L"PRESENT" : L"ABSENT";
}

const wchar_t* AccountedText(const FatigueFSM& fsm)
{
    if (!fsm.settled) {
        return L"NONE";
    }
    return fsm.interval_presence == PRESENCE_PRESENT ? L"PRESENT" : L"ABSENT";
}

const wchar_t* EvidenceText(PresenceEvidence evidence)
{
    switch (evidence) {
    case PRESENCE_EVIDENCE_PRESENT: return L"EV_PRESENT";
    case PRESENCE_EVIDENCE_ABSENT:  return L"EV_ABSENT";
    default:                        return L"EV_NONE";
    }
}

unsigned __stdcall WorkerThread(void* parameter)
{
    SharedState* state = static_cast<SharedState*>(parameter);
    const EdgeGlowConfig* config = Config_Get();
    LOG_INFO(L"监测已启动 / Monitoring started");
    if (!Camera_InitSubsystem()) {
        state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::CAMERA_ERROR));
        SetLastErrorTelemetry(state, ERROR_DLL_INIT_FAILED, L"Camera subsystem init failed");
        return 0;
    }
    if (!Inference_Init()) {
        state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::MODEL_ERROR));
        SetLastErrorTelemetry(state, ERROR_MOD_NOT_FOUND, L"Inference/model init failed");
        Camera_ShutdownSubsystem();
        return 0;
    }
    WorkStats stats;
    WorkStats_Load(&stats);
    WorkStats_RollDay(&stats, WorkStats_LocalDayKey());
    const int initialWorkMin = config->work_duration_min > 0
                                   ? config->work_duration_min
                                   : EG_RHYTHM_WORK_DEFAULT_MIN;
    const int initialRestMin = config->rest_duration_min > 0
                                   ? config->rest_duration_min
                                   : EG_RHYTHM_REST_DEFAULT_MIN;
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, static_cast<float>(initialWorkMin) * 60.0f,
                    static_cast<float>(initialRestMin) * 60.0f);
    FatigueState persisted{};
    if (FatigueState_Load(&persisted)) {
        FatigueFSM_SetScore(&fsm, FatigueState_ApplyOfflineDecay(
            persisted.fatigue_score, persisted.saved_at_unix_ms,
            FatigueState_NowUnixMs(), static_cast<float>(initialRestMin) * 60.0f));
    }
    PostureAnalyzer posture;
    Posture_Init(&posture);
    float baselineAspect = config->base_aspect_ratio;
    if (config->has_baseline) {
        Posture_SetBaseline(&posture, config->base_shoulder_width, config->base_neck_dy);
        state->calib_status.store(posture.has_baseline ? 2 : 0);
    }
    CalibrationSession calibration;
    PostureReminder postureReminder;
    ULONGLONG lastFrameTick = 0, lastSaveTick = GetTickCount64();
    int intervalSec = config->sample_interval_sec;
    FsmState reportedState = FSM_UNKNOWN;
    const auto publish = [&]() {
        state->fatigue_score.store(FatigueFSM_GetScore(&fsm));
        state->reminder_active.store(fsm.load.reminder_active);
        AcquireSRWLockExclusive(&state->telemetry_lock);
        state->today_work_sec=stats.work_sec; state->today_rest_sec=stats.rest_sec;
        state->today_poor_sec=stats.poor_posture_sec;
        state->today_unknown_sec=stats.unknown_sec;
        state->current_streak_sec=stats.current_streak_sec; state->longest_streak_sec=stats.longest_streak_sec;
        state->today_reminders=stats.reminder_count;
        state->telemetry.mock_mode=Inference_IsMockMode();
        state->telemetry.sample_interval_sec=intervalSec;
        state->telemetry.calibration_samples=calibration.progress();
        state->telemetry.presence_state=static_cast<int>(fsm.presence);
        state->telemetry.present=fsm.presence==PRESENCE_PRESENT;
        ReleaseSRWLockExclusive(&state->telemetry_lock);
        AcquireSRWLockExclusive(&state->calib_lock);
        state->has_baseline=posture.has_baseline;
        state->baseline_pose.shoulder_width_px=posture.base_shoulder_width;
        state->baseline_pose.nose_to_shoulder_dy=posture.base_neck_dy;
        ReleaseSRWLockExclusive(&state->calib_lock);
        if(g_hwnd) PostMessageW(g_hwnd,kStatusMessage,0,0);
    };
    const auto invalidate = [&]() {
        FatigueFSM_InvalidateObservation(&fsm);
        Posture_ClearTransient(&posture);
        state->posture_reminder_until_ms.store(0);
        lastFrameTick=0;
    };
    publish();
    state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::RUNNING));
    while(state->is_running.load()) {
        if(Tray_IsUserPaused() || Tray_IsSystemSuspended()) {
            invalidate();
            if(calibration.active()) { calibration.cancel(); state->calib_status.store(3); }
            if(WaitForSingleObject(g_stopEvent,200)==WAIT_OBJECT_0) break;
            continue;
        }
        const ULONGLONG cycleStart=GetTickCount64();
        {
            // 节律可在状态面板中调整：配置变化立即应用到当前状态机（无需重启）。
            const EdgeGlowConfig* cfgNow=Config_Get();
            const int workMin=cfgNow->work_duration_min>0?cfgNow->work_duration_min:EG_RHYTHM_WORK_DEFAULT_MIN;
            const int restMin=cfgNow->rest_duration_min>0?cfgNow->rest_duration_min:EG_RHYTHM_REST_DEFAULT_MIN;
            const float workSec=static_cast<float>(workMin)*60.0f;
            const float restSec=static_cast<float>(restMin)*60.0f;
            if(fsm.work_duration_sec!=workSec||fsm.rest_duration_sec!=restSec) {
                FatigueFSM_SetDurations(&fsm,workSec,restSec);
                LOG_INFO(L"Rhythm updated: work=%dmin rest=%dmin",workMin,restMin);
            }
        }
        if(state->reset_request.exchange(false)) {
            FatigueFSM_Reset(&fsm); Posture_Reset(&posture); postureReminder.reset();
            WorkStats_OnReset(&stats); lastFrameTick=0;
            state->posture_reminder_until_ms.store(0);
            FatigueState_Save(0.0f);
        }
        if(state->calibrate_request.exchange(false)) {
            calibration.start(cycleStart);
            state->calib_status.store(1);
            LOG_INFO(L"Calibration session started");
        }
        if(WorkStats_RollDay(&stats,WorkStats_LocalDayKey())) WorkStats_Save(&stats);
        if(cycleStart-lastSaveTick>=30000) {
            FatigueState_Save(FatigueFSM_GetScore(&fsm)); WorkStats_Save(&stats);
            lastSaveTick=cycleStart;
        }
        CaptureTransform transform{};
        CaptureFrame frame{};
        frame.rgb192=g_frame_rgb;
        const double captureStart=SteadyNowMs();
        const CaptureStatus capture=Camera_Capture(&frame,&transform,g_stopEvent);
        const float captureMs=static_cast<float>(SteadyNowMs()-captureStart);
        if(!state->is_running.load() || capture==CaptureStatus::CANCELLED) break;
        if(Tray_IsUserPaused() || Tray_IsSystemSuspended()) {
            SecureZeroMemory(g_frame_rgb,sizeof(g_frame_rgb));
            invalidate();
            continue;
        }
        float keypoints[EG_INFERENCE_KEYPOINTS][3]{};
        float inferenceMs=0.0f;
        bool inferred=false;
        if(capture==CaptureStatus::SUCCESS) {
            PresenceDump_SaveFrame(g_frame_rgb);
            const double start=SteadyNowMs();
            inferred=Inference_Run(g_frame_rgb,keypoints,nullptr);
            inferenceMs=static_cast<float>(SteadyNowMs()-start);
        }
        if(capture!=CaptureStatus::SUCCESS || !inferred) {
            invalidate();
            state->current_state.store(capture==CaptureStatus::DEVICE_BUSY ? AppState::PAUSED_MEETING : AppState::AWAY_RESTING);
            state->runtime_status.store(static_cast<uint8_t>(capture==CaptureStatus::DEVICE_BUSY ?
                RuntimeStatus::RUNNING : capture!=CaptureStatus::SUCCESS ? RuntimeStatus::CAMERA_ERROR : RuntimeStatus::INFERENCE_ERROR));
            SetLastErrorTelemetry(state,ERROR_GEN_FAILURE,capture!=CaptureStatus::SUCCESS ? L"Camera capture unavailable" : L"Inference failed");
            AcquireSRWLockExclusive(&state->telemetry_lock);
            state->telemetry.preview_valid=false;
            state->telemetry.camera_status=static_cast<int>(capture);
            state->telemetry.capture_ms=captureMs;
            state->telemetry.pose_usable=false;
            ReleaseSRWLockExclusive(&state->telemetry_lock);
            float w=0,d=0;
            if(calibration.update(GetTickCount64(),nullptr,&w,&d)==CalibrationSession::Result::Failed)
                state->calib_status.store(3);
        } else {
            state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::RUNNING));
            SetLastErrorTelemetry(state,0,L"");
            AcquireSRWLockExclusive(&state->telemetry_lock);
            state->telemetry.preview_valid=true;
            memcpy(state->telemetry.preview_frame,g_frame_rgb,sizeof(g_frame_rgb));
            for(int k=0;k<EG_INFERENCE_KEYPOINTS;++k)
                state->telemetry.preview_keypoints[k]={keypoints[k][1],keypoints[k][0],keypoints[k][2]};
            ReleaseSRWLockExclusive(&state->telemetry_lock);
            const bool geometryValid=Camera_NormalizeKeypoints(keypoints,transform);
            const bool imageUsable=Presence_ImageUsable(frame.avg_luma);
            PresenceResult presence=Presence_Evaluate(keypoints);
            if(!geometryValid || !imageUsable) presence.evidence=PRESENCE_EVIDENCE_ABSENT;
            PoseDescriptor pose{};
            Posture_ComputeDescriptor(keypoints,&pose);
            const bool poseUsable=geometryValid && imageUsable && Posture_IsUsable(&pose);
            const float aspect=transform.src_height>0 ? static_cast<float>(transform.src_width)/transform.src_height : 1.0f;
            if(posture.has_baseline && std::fabs(aspect/baselineAspect-1.0f)>0.01f) {
                Posture_Init(&posture);
                state->calib_status.store(0);
                LOG_INFO(L"Camera aspect changed; recalibration required");
            }
            const float dt=lastFrameTick && frame.tick_ms>lastFrameTick ?
                static_cast<float>(frame.tick_ms-lastFrameTick)/1000.0f : 0.0f;
            lastFrameTick=frame.tick_ms;
            float width=0,depth=0;
            const auto calibrationResult=calibration.update(frame.tick_ms,
                presence.evidence==PRESENCE_EVIDENCE_PRESENT && poseUsable ? &pose : nullptr,&width,&depth);
            if(calibrationResult==CalibrationSession::Result::Ready) {
                const bool saved=Config_WriteBaseline(width,depth,aspect);
                if(saved) {
                    Posture_SetBaseline(&posture,width,depth);
                    baselineAspect=aspect; postureReminder.reset();
                    LOG_INFO(L"Calibration completed: width=%.4f depth=%.4f aspect=%.3f",width,depth,aspect);
                }
                state->calib_status.store(saved?2:4);
            } else if(calibrationResult==CalibrationSession::Result::Failed) {
                state->calib_status.store(3);
                LOG_WARN(L"Calibration timed out without stable usable samples");
            }
            PostureFlags flags{};
            if(poseUsable && presence.evidence==PRESENCE_EVIDENCE_PRESENT)
                Posture_Analyze(&posture,&pose,dt,&flags);
            else Posture_ClearTransient(&posture);
            FsmState fsmState=FSM_UNKNOWN;
            FatigueFSM_Update(&fsm,presence.evidence,poseUsable?&flags:nullptr,dt,&fsmState);
            state->current_state.store(static_cast<AppState>(fsmState));
            WorkStats_OnSample(&stats,fsm.interval_sec,fsm.interval_presence,
                Posture_IsPoor(&flags),FatigueFSM_GetScore(&fsm),fsm.load.reminder_fired);
            if(fsm.load.reminder_fired) {
                WorkStats_Save(&stats); FatigueState_Save(FatigueFSM_GetScore(&fsm));
                LOG_INFO(L"Work reminder triggered");
            }
            if(postureReminder.update(frame.tick_ms,dt,
                fsm.interval_presence==PRESENCE_PRESENT && poseUsable,flags)) {
                state->posture_reminder_until_ms.store(GetTickCount64()+EG_GLOW_PREVIEW_MS);
                LOG_INFO(L"Posture/activity reminder triggered (lean=%d down=%d static=%d)",
                         flags.leaning,flags.head_down,flags.static_posture);
            }
            if(fsm.presence!=PRESENCE_PRESENT) state->posture_reminder_until_ms.store(0);
            AcquireSRWLockExclusive(&state->telemetry_lock);
            Telemetry& t=state->telemetry;
            t.camera_status=static_cast<int>(capture); t.avg_luma=frame.avg_luma;
            t.capture_ms=captureMs; t.inference_ms=inferenceMs;
            t.shoulder_width=pose.shoulder_width; t.neck_dy=pose.neck_dy;
            t.center_x=pose.center_x; t.center_y=pose.center_y; t.avg_confidence=pose.avg_confidence;
            t.presence_confidence=presence.confidence; t.pose_usable=poseUsable;
            t.leaning=flags.leaning; t.head_down=flags.head_down; t.static_posture=flags.static_posture;
            t.low_light=!imageUsable; t.last_sample_tick_ms=frame.tick_ms;
            const int indices[7]={0,3,4,5,6,9,10};
            for(int i=0;i<7;++i) {
                const int k=indices[i];
                t.keypoints[i]={keypoints[k][1],keypoints[k][0],keypoints[k][2]};
            }
            ReleaseSRWLockExclusive(&state->telemetry_lock);
            if (fsmState != reportedState) {
                LOG_INFO(EdgeGlow_Text(L"状态：%ls", L"Status: %ls"), AppStateText(static_cast<AppState>(fsmState)));
                reportedState = fsmState;
            }
            LOG_DEBUG(L"Sample: presence=%ls evidence=%ls P=%.3f geometry=%d usable=%d dt=%.2f accounted=%ls load=%.2f flags=%d/%d/%d cap=%.1fms infer=%.1fms",
                PresenceText(fsm.presence),EvidenceText(presence.evidence),presence.confidence,presence.geometry_ok,
                poseUsable,dt,AccountedText(fsm),FatigueFSM_GetScore(&fsm),
                flags.leaning,flags.head_down,flags.static_posture,captureMs,inferenceMs);
        }
        SecureZeroMemory(g_frame_rgb,sizeof(g_frame_rgb));
        SecureZeroMemory(keypoints,sizeof(keypoints));
        intervalSec=calibration.active()?1:SamplePolicy_NextIntervalSec(
            config->sample_interval_sec,fsm.presence,GetInputIdleMs());
        publish();
        const DWORD inputTick=GetTickCount()-GetInputIdleMs();
        while(state->is_running.load() && GetTickCount64()-cycleStart<static_cast<ULONGLONG>(intervalSec)*1000) {
            if(WaitForSingleObject(g_stopEvent,200)==WAIT_OBJECT_0) break;
            if(state->calibrate_request.load() || state->reset_request.load() ||
               Tray_IsUserPaused() || Tray_IsSystemSuspended()) break;
            if(intervalSec>config->sample_interval_sec &&
               GetTickCount()-GetInputIdleMs()!=inputTick) break;
        }
    }
    FatigueState_Save(FatigueFSM_GetScore(&fsm)); WorkStats_Save(&stats);
    SecureZeroMemory(g_frame_rgb,sizeof(g_frame_rgb));
    Inference_Shutdown(); Camera_ShutdownSubsystem();
    state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::STOPPED));
    LOG_INFO(L"Worker thread stopped");
    return 0;
}

bool ForegroundWindowCoversMonitor()
{
    HWND foreground = GetForegroundWindow();
    if (foreground == nullptr) {
        return false;
    }
    DWORD pid = 0;
    (void)GetWindowThreadProcessId(foreground, &pid);
    if (pid == GetCurrentProcessId()) {
        return false;
    }
    wchar_t className[64] = {};
    if (GetClassNameW(foreground, className, 64) > 0) {
        if (wcscmp(className, L"Progman") == 0 || wcscmp(className, L"WorkerW") == 0 ||
            wcscmp(className, L"Shell_TrayWnd") == 0 ||
            wcscmp(className, L"Shell_SecondaryTrayWnd") == 0) {
            return false;
        }
    }
    RECT windowRect{};
    if (!GetWindowRect(foreground, &windowRect)) {
        return false;
    }
    const HMONITOR monitor = MonitorFromWindow(foreground, MONITOR_DEFAULTTONEAREST);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor == nullptr || !GetMonitorInfoW(monitor, &info)) {
        return false;
    }
    return windowRect.left <= info.rcMonitor.left && windowRect.top <= info.rcMonitor.top &&
           windowRect.right >= info.rcMonitor.right && windowRect.bottom >= info.rcMonitor.bottom;
}

bool QueryFullscreenSuppressed()
{
    QUERY_USER_NOTIFICATION_STATE state = QUNS_NOT_PRESENT;
    if (FAILED(SHQueryUserNotificationState(&state))) {
        return false;
    }
    if (state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE) {
        return true;
    }
    // QUNS_BUSY 也可能由我们自己的覆盖层触发；只有前台窗口确实覆盖整个显示器时才抑制，
    // 这样既能在覆盖层可见期间发现新的全屏应用，也不会形成自抑制循环。
    if (state == QUNS_BUSY) {
        return ForegroundWindowCoversMonitor();
    }
    return false;
}

void UpdateOverlayFrame()
{
    const ULONGLONG now = GetTickCount64();
    const float score = g_state.reset_request.load() ? 0.0f : g_state.fatigue_score.load();
    const bool preview = g_state.test_glow_active.load();
    const bool solid = g_state.test_solid_active.load();
    const bool isTest = preview || solid;
    const bool userPaused = Tray_IsUserPaused();
    const bool systemSuspended = Tray_IsSystemSuspended();
    const AppState currentAppState = g_state.current_state.load();
    const bool meetingBusy = (currentAppState == AppState::PAUSED_MEETING);
    const bool awayResting = (currentAppState == AppState::AWAY_RESTING);
    const bool reminderActive = g_state.reminder_active.load();
    const bool postureReminderActive = g_state.posture_reminder_until_ms.load() > now;
    const bool observedPresent = currentAppState == AppState::NORMAL_WORK ||
        currentAppState == AppState::SLOUCHING || currentAppState == AppState::LOW_ACTIVITY;
    const bool baseWanted = (reminderActive || postureReminderActive) && observedPresent &&
                            !awayResting && !userPaused && !systemSuspended && !meetingBusy;

    bool fullscreenBlocked = false;
    if (!isTest && baseWanted && g_overlayAvailable) {
        static ULONGLONG lastCheckTick = 0;
        static bool cachedBlocked = false;
        if (now - lastCheckTick >= 500) {
            lastCheckTick = now;
            cachedBlocked = QueryFullscreenSuppressed();
            if (cachedBlocked && now - g_lastFullscreenLogTick >= kFullscreenLogIntervalMs) {
                g_lastFullscreenLogTick = now;
                LOG_INFO(L"Overlay suppressed by foreground fullscreen");
            }
        }
        fullscreenBlocked = cachedBlocked;
    }

    const bool wantWork = !isTest && reminderActive && baseWanted && !fullscreenBlocked;
    const bool wantPosture = !isTest && postureReminderActive && baseWanted && !fullscreenBlocked;
    const bool wantReminder = wantWork || wantPosture;

    // 提醒带迟滞：由 WorkLoadEngine 的 reminder_active 决定触发/解除。
    // 传入虚高分数让 OverlayShouldShowReminder 只负责测试模式/暂停/全屏等开关，
    // 避免把迟滞状态重新降级成“按分数判断”。
    const bool eligible = OverlayShouldShowReminder(
        wantReminder ? 100.0f : 0.0f, preview, solid,
        userPaused, systemSuspended, meetingBusy, fullscreenBlocked);
    const float scoreForGlow = score < 100.0f ? 100.0f : score;
    const EdgeGlowConfig* config = Config_Get();

    static bool workEpisodeActive = false;
    static ULONGLONG workEpisodeStart = 0;
    if (wantWork) {
        if (!workEpisodeActive) {
            workEpisodeActive = true;
            workEpisodeStart = now;
        }
    } else {
        workEpisodeActive = false;
    }
    const double workElapsed = workEpisodeActive
        ? static_cast<double>(now - workEpisodeStart) / 1000.0 : 0.0;

    double envelope = 0.0;
    if (solid) {
        envelope = 1.0;
    } else if (preview) {
        const ULONGLONG glowStart = g_state.test_glow_started_ms.load();
        const double previewElapsed = now >= glowStart
            ? static_cast<double>(now - glowStart) / 1000.0 : 0.0;
        envelope = OverlayShortReminderEnvelope(previewElapsed);
    } else {
        const double workEnvelope = wantWork
            ? OverlayWorkReminderEnvelope(workElapsed) : 0.0;
        double postureEnvelope = 0.0;
        if (wantPosture) {
            const ULONGLONG until = g_state.posture_reminder_until_ms.load();
            const double remaining = until > now
                ? static_cast<double>(until - now) / 1000.0 : 0.0;
            const double shortElapsed = std::max(
                0.0, static_cast<double>(EG_GLOW_PREVIEW_MS) / 1000.0 - remaining);
            postureEnvelope = OverlayShortReminderEnvelope(shortElapsed);
        }
        envelope = std::max(workEnvelope, postureEnvelope);
    }
    if (!eligible) {
        envelope = 0.0;
    }
    const bool active = eligible && envelope > 0.001f;
    const bool suppressed = fullscreenBlocked;

    if (!g_overlayAvailable) {
        if (g_animationTimerId != 0) {
            (void)KillTimer(g_hwnd, g_animationTimerId);
            g_animationTimerId = 0;
            LOG_INFO(L"Overlay animation timer stopped (overlay unavailable)");
        }
        return;
    }

    if (!active) {
        if (!eligible && g_animationTimerId != 0) {
            (void)KillTimer(g_hwnd, g_animationTimerId);
            g_animationTimerId = 0;
            LOG_INFO(L"Overlay animation timer stopped");
        }
        const bool wasVisible = Overlay_IsVisible();
        const ULONGLONG start = GetTickCount64();
        Overlay_Update(false, score, 0.0f, 0, 0, 0, 0);
        const float renderMs = static_cast<float>(GetTickCount64() - start);
        if (wasVisible) {
            LOG_INFO(L"Overlay hidden");
        }
        UpdateOverlayTelemetry(&g_state, renderMs, false, suppressed, Overlay_GetMonitorCount());
        if (eligible) g_animationTimerId = SetTimer(g_hwnd, kAnimationTimer, 500, nullptr);
        return;
    }
    if (g_animationTimerId == 0) {
        g_animationTimerId = SetTimer(g_hwnd, kAnimationTimer, 50, nullptr);
        LOG_INFO(L"Overlay animation timer started (id=%llu)",
                 static_cast<unsigned long long>(g_animationTimerId));
    }

    (void)SetTimer(g_hwnd, kAnimationTimer, 50, nullptr);
    const int rgb = config->glow_color_rgb;
    const COLORREF color = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);

    const bool wasVisible = Overlay_IsVisible();
    const ULONGLONG start = GetTickCount64();
    // 新包络已包含脉冲/淡入淡出；breath_phase 传 1.0，透明度由 envelope 直接控制。
    Overlay_Update(true, scoreForGlow, 1.0f, color,
                   config->min_width_px, config->max_width_px,
                   static_cast<int>(static_cast<float>(config->max_alpha) * envelope + 0.5f),
                   solid ? OverlayRenderMode::SolidRed : OverlayRenderMode::Normal);
    const float renderMs = static_cast<float>(GetTickCount64() - start);
    if (!wasVisible) {
        LOG_INFO(L"Overlay activated (mode=%ls score=%.1f monitors=%d)",
                 solid ? L"SolidRed" : L"Normal", scoreForGlow, Overlay_GetMonitorCount());
    }
    UpdateOverlayTelemetry(&g_state, renderMs, true, false, Overlay_GetMonitorCount());
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case EG_TRAY_MESSAGE:
        Tray_OnTrayIconMessage(hwnd, lParam);
        return 0;
    case kStatusMessage: {
        const AppState appState = g_state.current_state.load();
        const RuntimeStatus runtime = static_cast<RuntimeStatus>(g_state.runtime_status.load());
        Tray_UpdateStatusText(g_state.fatigue_score.load(), AppStateText(appState),
                              runtime, IsMockBuild());
        UpdateOverlayFrame();
        return 0;
    }
    case EG_OVERLAY_REFRESH_MESSAGE:
        UpdateOverlayFrame();
        return 0;
    case EG_SHOW_PANEL_MESSAGE:
        StatusWindow_Show();
        return 0;
    case EG_SHOW_PREVIEW_MESSAGE:
        PreviewWindow_Show();
        return 0;
    case EG_UPDATE_RESULT_MESSAGE:
        Tray_OnUpdateResult(hwnd, wParam, lParam, &g_state);
        return 0;
    case WM_COMMAND:
        Tray_OnCommand(hwnd, wParam, &g_state);
        return 0;
    case WM_TIMER:
        if (wParam == kAnimationTimer) {
            UpdateOverlayFrame();
        } else {
            Tray_OnTimer(hwnd, wParam, &g_state);
        }
        return 0;
    case WM_WTSSESSION_CHANGE:
        Tray_OnSessionChange(hwnd, wParam, &g_state);
        return 0;
    case WM_POWERBROADCAST:
        return Tray_OnPowerBroadcast(hwnd, wParam, &g_state);
    case WM_SETTINGCHANGE:
        if (wParam == SPI_SETWORKAREA) {
            LOG_INFO(L"Work area changed; rebuilding overlay monitors");
            Overlay_RebuildMonitors(g_hinstance, Config_Get()->max_width_px);
            g_overlayAvailable = Overlay_GetMonitorCount() > 0;
            UpdateOverlayFrame();
        }
        return 0;
    case WM_DISPLAYCHANGE:
        LOG_INFO(L"WM_DISPLAYCHANGE received; rebuilding overlay monitors");
        Overlay_RebuildMonitors(g_hinstance, Config_Get()->max_width_px);
        g_overlayAvailable = Overlay_GetMonitorCount() > 0;
        UpdateOverlayFrame();
        return 0;
    case WM_CLOSE:
        g_state.is_running.store(false);
        if (g_stopEvent != nullptr) {
            (void)SetEvent(g_stopEvent);
        }
        (void)DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

void EnableDpiAwareness()
{
    if (SetProcessDPIAware()) {
        LOG_DEBUG(L"Process DPI awareness enabled");
    }
}

} // namespace

int EdgeGlowMain(HINSTANCE hInstance)
{
    g_hinstance = hInstance;

    const wchar_t* commandLine = GetCommandLineW();
    const bool autostartLaunch = wcsstr(commandLine, L"--autostart") != nullptr;
    if (wcsstr(commandLine, L"--uninstall-autostart") != nullptr) {
        const bool cleared = Tray_ClearAutoStartCommand();
        return cleared ? 0 : 1;
    }

    Log_Init();

    // 同一 Windows 会话（同一用户桌面）只允许一个实例：摄像头、托盘与 Overlay 都是会话级资源。
    InstanceMutexGuard instanceMutex;
    instanceMutex.handle = CreateMutexW(nullptr, TRUE, kInstanceMutexName);
    const DWORD mutexError = GetLastError();
    if (instanceMutex.handle == nullptr) {
        Log_Win32Error(LOG_LEVEL_WARN, L"Single-instance mutex creation failed", mutexError);
    } else if (mutexError == ERROR_ALREADY_EXISTS) {
        (void)CloseHandle(instanceMutex.handle);
        instanceMutex.handle = nullptr;
        if (autostartLaunch) {
            LOG_INFO(L"Another EdgeGlow instance is running; autostart launch exits quietly");
        } else {
            const bool activated = ActivateExistingInstance();
            LOG_WARN(L"Another EdgeGlow instance is running; existing panel activated=%d",
                     activated ? 1 : 0);

        }
        Log_Shutdown();
        return 0;
    }

    Config_Init();
    Log_SetLevel(static_cast<LogLevel>(Config_Get()->log_level));
    PresenceDump_SetLevel(Config_Get()->log_level);
    LOG_INFO(L"EdgeGlow V%ls starting (build=%ls, launch=%ls)",
             EDGEGLOW_VERSION_TEXT, IsMockBuild() ? L"MOCK" : L"REAL",
             autostartLaunch ? L"autostart" : L"manual");
    LOG_DEBUG(L"Rhythm (default 50/10): work=%dmin rest=%dmin",
             Config_Get()->work_duration_min, Config_Get()->rest_duration_min);
    LOG_DEBUG(L"Paths: ini=%ls log=%ls", Config_GetIniPath(), Log_GetCurrentFilePath());
    if (PresenceDump_Enabled()) {
        LOG_INFO(L"Presence dump enabled (debug log level): frames saved to %ls\\presence",
                 Log_GetDirectory());
    }

    EnableDpiAwareness();

    HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool comInitialized = SUCCEEDED(comResult);
    if (!comInitialized) {
        LOG_WARN(L"CoInitializeEx(APARTMENTTHREADED) hr=0x%08lX", (unsigned long)comResult);
    }

    GdiplusStartupInput gdiplusInput;
    gdiplusInput.GdiplusVersion = 1;
    gdiplusInput.DebugEventCallback = nullptr;
    gdiplusInput.SuppressBackgroundThread = FALSE;
    gdiplusInput.SuppressExternalCodecs = FALSE;
    const Status gdiplusStatus = GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr);
    if (gdiplusStatus != Ok) {
        LOG_ERROR(L"GdiplusStartup failed status=%d", static_cast<int>(gdiplusStatus));
    }

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = hInstance;
    windowClass.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    windowClass.hIconSm = windowClass.hIcon;
    windowClass.lpszClassName = kWindowClass;
    if (RegisterClassExW(&windowClass) == 0) {
        LOG_ERROR(L"RegisterClassExW failed");
        GdiplusShutdown(g_gdiplusToken);
        if (comInitialized) {
            CoUninitialize();
        }
        Log_Shutdown();
        return 1;
    }

    g_hwnd = CreateWindowExW(0, kWindowClass, L"EdgeGlow", WS_POPUP,
                             0, 0, 1, 1, nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        LOG_ERROR(L"CreateWindowExW failed");
        GdiplusShutdown(g_gdiplusToken);
        if (comInitialized) {
            CoUninitialize();
        }
        Log_Shutdown();
        return 1;
    }

    Tray_Init(g_hwnd, hInstance, &g_state);
    if (!StatusWindow_Init(hInstance, &g_state, g_hwnd)) {
        LOG_WARN(L"Status window initialization failed; diagnostics panel unavailable");
    }
    if (!PreviewWindow_Init(hInstance, &g_state)) {
        LOG_WARN(L"Pose preview window initialization failed");
    }
    if (!DonationWindow_Init(hInstance)) {
        LOG_WARN(L"Donation window initialization failed");
    }
    StatusWindow_Show();
    // Debug shortcut: EdgeGlow.exe --preview opens the skeleton preview on start.
    if (wcsstr(GetCommandLineW(), L"--preview") != nullptr) {
        PreviewWindow_Show();
    }

    g_overlayAvailable = Overlay_Init(hInstance, Config_Get()->max_width_px);
    if (!g_overlayAvailable) {
        LOG_ERROR(L"Overlay initialization failed (monitors=%d); glow will not be shown",
                  Overlay_GetMonitorCount());
        SetLastErrorTelemetry(&g_state, ERROR_GEN_FAILURE, L"Overlay initialization failed");
    } else {
        LOG_INFO(L"%ls", EdgeGlow_Text(L"边缘提醒已就绪", L"Edge reminder ready"));
    }

    {
        AcquireSRWLockExclusive(&g_state.telemetry_lock);
        g_state.telemetry.overlay_monitor_count = Overlay_GetMonitorCount();
        g_state.telemetry.overlay_last_ok = g_overlayAvailable;
        ReleaseSRWLockExclusive(&g_state.telemetry_lock);
    }

    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    unsigned threadId = 0;
    g_workerThread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, WorkerThread, &g_state, 0, &threadId));
    if (g_workerThread == nullptr) {
        LOG_ERROR(L"_beginthreadex failed");
        g_state.runtime_status.store(static_cast<uint8_t>(RuntimeStatus::STOPPED));
    }

    MSG message = {};
    BOOL result = 0;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) != 0) {
        if (result == -1) {
            LOG_ERROR(L"GetMessageW returned -1");
            break;
        }
        (void)TranslateMessage(&message);
        (void)DispatchMessageW(&message);
    }

    LOG_INFO(L"Shutdown requested");
    g_state.is_running.store(false);
    if (g_stopEvent != nullptr) {
        (void)SetEvent(g_stopEvent);
    }
    if (g_workerThread != nullptr) {
        const DWORD waitResult = WaitForSingleObject(g_workerThread, kWorkerExitTimeoutMs);
        if (waitResult == WAIT_TIMEOUT) {
            LOG_WARN(L"Worker thread did not exit within %lu ms; continuing shutdown",
                     static_cast<unsigned long>(kWorkerExitTimeoutMs));
        }
        (void)CloseHandle(g_workerThread);
        g_workerThread = nullptr;
    }
    if (g_stopEvent != nullptr) {
        (void)CloseHandle(g_stopEvent);
        g_stopEvent = nullptr;
    }

    if (g_animationTimerId != 0) {
        (void)KillTimer(g_hwnd, g_animationTimerId);
        g_animationTimerId = 0;
    }
    Tray_Shutdown(g_hwnd);
    DonationWindow_Shutdown();
    PreviewWindow_Shutdown();
    StatusWindow_Shutdown();
    Overlay_Shutdown();
    (void)DestroyWindow(g_hwnd);
    g_hwnd = nullptr;
    GdiplusShutdown(g_gdiplusToken);
    if (comInitialized) {
        CoUninitialize();
    }
    LOG_INFO(L"EdgeGlow stopped");
    Log_Shutdown();
    return 0;
}

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int)
{
    return EdgeGlowMain(hInstance);
}

#ifdef __MINGW32__
int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE, LPSTR, int)
{
    return EdgeGlowMain(hInstance);
}
#endif
