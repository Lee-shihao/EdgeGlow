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
const double kPi = 3.14159265358979323846;
const DWORD kWorkerExitTimeoutMs = 5000;
const int kCalibrationMinFrames = 3;
const int kCalibrationMaxFrames = 8;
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
alignas(32) uint8_t g_frame_pair[2][192 * 192 * 3] = {};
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

struct CalibrationAccumulator {
    int frames = 0;
    float shoulder_sum = 0.0f;
    float neck_sum = 0.0f;
    float min_shoulder = 1e9f;
    float max_shoulder = 0.0f;
    float min_neck = 1e9f;
    float max_neck = 0.0f;
};

void CalibrationAccumulator_Reset(CalibrationAccumulator* acc)
{
    *acc = CalibrationAccumulator{};
}

void CalibrationAccumulator_Add(CalibrationAccumulator* acc, const PoseDescriptor& pose)
{
    acc->shoulder_sum += pose.shoulder_width;
    acc->neck_sum += pose.neck_dy;
    if (pose.shoulder_width < acc->min_shoulder) acc->min_shoulder = pose.shoulder_width;
    if (pose.shoulder_width > acc->max_shoulder) acc->max_shoulder = pose.shoulder_width;
    if (pose.neck_dy < acc->min_neck) acc->min_neck = pose.neck_dy;
    if (pose.neck_dy > acc->max_neck) acc->max_neck = pose.neck_dy;
    ++acc->frames;
}

bool CalibrationAccumulator_IsConsistent(const CalibrationAccumulator* acc)
{
    if (acc->frames < 2) {
        return false;
    }
    const float span_shoulder = acc->max_shoulder - acc->min_shoulder;
    const float span_neck = acc->max_neck - acc->min_neck;
    return span_shoulder <= 0.02f && span_neck <= 0.02f;
}

void CalibrationAccumulator_Mean(const CalibrationAccumulator* acc,
                                 float* out_shoulder, float* out_neck)
{
    const float count = static_cast<float>(acc->frames > 0 ? acc->frames : 1);
    *out_shoulder = acc->shoulder_sum / count;
    *out_neck = acc->neck_sum / count;
}

const wchar_t* PresenceText(PresenceState state)
{
    return state == PRESENCE_PRESENT ? L"PRESENT" : L"ABSENT";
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
    LOG_INFO(L"Worker thread started");
    const EdgeGlowConfig* config = Config_Get();

    if (!Camera_InitSubsystem()) {
        state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::CAMERA_ERROR));
        SetLastErrorTelemetry(state, ERROR_DLL_INIT_FAILED, L"Camera subsystem init failed");
        LOG_ERROR(L"Camera subsystem init failed; worker exiting");
        if (g_hwnd != nullptr) {
            (void)PostMessageW(g_hwnd, kStatusMessage, 0, 0);
        }
        return 0;
    }

    if (!Inference_Init()) {
        state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::MODEL_ERROR));
        SetLastErrorTelemetry(state, ERROR_MOD_NOT_FOUND, L"Inference/model init failed");
        LOG_ERROR(L"Inference init failed; worker exiting");
        Camera_ShutdownSubsystem();
        if (g_hwnd != nullptr) {
            (void)PostMessageW(g_hwnd, kStatusMessage, 0, 0);
        }
        return 0;
    }

    {
        AcquireSRWLockExclusive(&state->telemetry_lock);
        state->telemetry.mock_mode = Inference_IsMockMode();
        ReleaseSRWLockExclusive(&state->telemetry_lock);
    }
    state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::RUNNING));

    WorkStats stats;
    WorkStats_Load(&stats);
    const uint32_t startupDay = WorkStats_LocalDayKey();
    if (startupDay != 0 && WorkStats_RollDay(&stats, startupDay)) {
        LOG_INFO(L"Work stats: new day %u, previous archived", startupDay);
    }
    const auto publishStats = [&]() {
        AcquireSRWLockExclusive(&state->telemetry_lock);
        state->today_work_sec = stats.work_sec;
        state->today_rest_sec = stats.rest_sec;
        state->today_poor_sec = stats.poor_posture_sec;
        state->current_streak_sec = stats.current_streak_sec;
        state->longest_streak_sec = stats.longest_streak_sec;
        state->today_reminders = stats.reminder_count;
        ReleaseSRWLockExclusive(&state->telemetry_lock);
    };
    publishStats();

    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, static_cast<float>(EG_WORK_DURATION_SEC),
                    static_cast<float>(EG_REST_DURATION_SEC));
    PostureAnalyzer postureAnalyzer;
    Posture_Init(&postureAnalyzer);
    CalibrationAccumulator calibration;
    CalibrationAccumulator_Reset(&calibration);
    FatigueState persistedState = {};
    if (FatigueState_Load(&persistedState)) {
        const float restoredScore = FatigueState_ApplyOfflineDecay(
            persistedState.fatigue_score,
            persistedState.saved_at_unix_ms,
            FatigueState_NowUnixMs(),
            static_cast<float>(EG_REST_DURATION_SEC));
        FatigueFSM_SetScore(&fsm, restoredScore);
        state->fatigue_score.store(restoredScore);
        LOG_INFO(L"Fatigue state restored: score=%.1f savedAtMs=%llu",
                 restoredScore,
                 static_cast<unsigned long long>(persistedState.saved_at_unix_ms));
    } else {
        FatigueFSM_SetScore(&fsm, 0.0f);
        state->fatigue_score.store(0.0f);
        LOG_INFO(L"Fatigue state unavailable; starting at zero");
    }
    (void)FatigueState_Save(FatigueFSM_GetScore(&fsm));
    if (config->has_baseline) {
        Posture_SetBaseline(&postureAnalyzer, config->base_shoulder_width, config->base_neck_dy);
        AcquireSRWLockExclusive(&state->calib_lock);
        state->has_baseline = true;
        state->baseline_pose.shoulder_width_px = config->base_shoulder_width;
        state->baseline_pose.nose_to_shoulder_dy = config->base_neck_dy;
        ReleaseSRWLockExclusive(&state->calib_lock);
    }

    float keypoints[EG_INFERENCE_KEYPOINTS][3] = {};
    AppState previousState = AppState::NORMAL_WORK;
    ULONGLONG lastStateSaveTick = GetTickCount64();
    static const int kKeypointIndices[7] = {0, 3, 4, 5, 6, 9, 10};
    const ULONGLONG kStateSaveIntervalMs = 30000;

    const auto saveFatigueState = [&]() {
        (void)FatigueState_Save(FatigueFSM_GetScore(&fsm));
    };

    int currentIntervalSec = config->sample_interval_sec > 0
                                 ? config->sample_interval_sec
                                 : EG_SAMPLE_DEFAULT_INTERVAL_SEC;
    state->telemetry.sample_interval_sec = currentIntervalSec;
    ULONGLONG lastFrameTickMs = 0;  // 上一帧证据的抓拍时刻，用于计算实际 dt

    const auto waitNextCycle = [&](ULONGLONG cycleStartTick) -> bool {
        const ULONGLONG elapsed = GetTickCount64() - cycleStartTick;
        const ULONGLONG targetMs = static_cast<ULONGLONG>(currentIntervalSec) * 1000ULL;
        DWORD waitMs = 100;
        if (targetMs > elapsed) {
            const ULONGLONG remain = targetMs - elapsed;
            waitMs = static_cast<DWORD>(remain > 60000ULL ? 60000ULL : remain);
        }
        return WaitForSingleObject(g_stopEvent, waitMs) != WAIT_OBJECT_0;
    };

    while (state->is_running.load()) {
        // 暂停/锁屏/挂起：不采样、不变状态，短轮询以便尽快恢复。
        if (Tray_IsUserPaused() || Tray_IsSystemSuspended() ||
            state->current_state.load() == AppState::PAUSED_SYSTEM) {
            lastFrameTickMs = 0;  // 恢复后首帧 dt 按基准周期处理，不补偿暂停时长
            if (WaitForSingleObject(g_stopEvent, 500) == WAIT_OBJECT_0) {
                break;
            }
            continue;
        }

        const ULONGLONG cycleStart = GetTickCount64();
        if ((cycleStart - lastStateSaveTick) >= kStateSaveIntervalMs) {
            saveFatigueState();
            (void)WorkStats_Save(&stats);
            lastStateSaveTick = cycleStart;
        }
        const uint32_t today = WorkStats_LocalDayKey();
        if (today != 0 && WorkStats_RollDay(&stats, today)) {
            LOG_INFO(L"Work stats: rolled to new day %u", today);
            (void)WorkStats_Save(&stats);
            publishStats();
        }

        CaptureTransform transform = {};
        CaptureFrame capture_frames[2] = {};
        capture_frames[0].rgb192 = g_frame_pair[0];
        capture_frames[1].rgb192 = g_frame_pair[1];
        const double captureStart = SteadyNowMs();
        const CaptureStatus capture = Camera_CapturePair192(
            &capture_frames[0], &capture_frames[1], &transform, EG_SAMPLE_PAIR_HOLD_MS);
        const float captureMs = static_cast<float>(SteadyNowMs() - captureStart);

        if (capture != CaptureStatus::SUCCESS) {
            SecureZeroMemory(g_frame_pair, sizeof(g_frame_pair));

            if (state->reset_request.exchange(false)) {
                FatigueFSM_Reset(&fsm);
                Posture_Reset(&postureAnalyzer);
                WorkStats_OnReset(&stats);
                LOG_INFO(L"Work load reset by user");
                saveFatigueState();
            }
            if (state->calibrate_request.exchange(false)) {
                state->calib_status.store(3);
                LOG_WARN(L"Calibration failed: camera capture unsuccessful (status=%d)", (int)capture);
            }

            AcquireSRWLockExclusive(&state->telemetry_lock);
            state->telemetry.camera_status = static_cast<int>(capture);
            state->telemetry.capture_ms = captureMs;
            state->telemetry.last_sample_tick_ms = GetTickCount64();
            ReleaseSRWLockExclusive(&state->telemetry_lock);

            if (capture == CaptureStatus::DEVICE_BUSY) {
                state->current_state.store(AppState::PAUSED_MEETING);
                state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::RUNNING));
            } else {
                state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::CAMERA_ERROR));
                SetLastErrorTelemetry(state, ERROR_NOT_FOUND, L"Camera capture failed");
            }
            if (g_hwnd != nullptr) {
                (void)PostMessageW(g_hwnd, kStatusMessage, 0, 0);
            }
            if (!waitNextCycle(cycleStart)) {
                break;
            }
            continue;
        }

        // 一次设备会话抓拍两帧（间隔 EG_SAMPLE_PAIR_HOLD_MS）。两帧作为
        // “连续两次证据”直接送入状态机确认，不需要两次重新打开摄像头。
        for (int frameIndex = 0; frameIndex < 2; ++frameIndex) {
            CaptureFrame& frame = capture_frames[frameIndex];
            uint8_t* frame_rgb = g_frame_pair[frameIndex];
            const float averageLuma = frame.avg_luma;
            const ULONGLONG frameTickMs = frame.tick_ms;

            SecureZeroMemory(keypoints, sizeof(keypoints));
            const double inferenceStart = SteadyNowMs();
            // 调试留证（DEBUG/TRACE 级别）：在推理前保存实际用于判定的画面，
            // 便于事后分析误判样本的关键点/亮度/画面特征。
            const wchar_t* dumpedName = PresenceDump_SaveFrame(frame_rgb);
            const bool inferred = Inference_Run(frame_rgb, keypoints, nullptr);
            const float inferenceMs = static_cast<float>(SteadyNowMs() - inferenceStart);
            if (inferred) {
                AcquireSRWLockExclusive(&state->telemetry_lock);
                Telemetry& preview = state->telemetry;
                preview.preview_valid = true;
                memcpy(preview.preview_frame, frame_rgb, 192 * 192 * 3);
                for (int k = 0; k < EG_INFERENCE_KEYPOINTS; ++k) {
                    preview.preview_keypoints[k].x = keypoints[k][1];
                    preview.preview_keypoints[k].y = keypoints[k][0];
                    preview.preview_keypoints[k].score = keypoints[k][2];
                }
                ReleaseSRWLockExclusive(&state->telemetry_lock);
            }
            SecureZeroMemory(frame_rgb, 192 * 192 * 3);

            if (!inferred) {
                if (state->reset_request.exchange(false)) {
                    FatigueFSM_Reset(&fsm);
                    Posture_Reset(&postureAnalyzer);
                    WorkStats_OnReset(&stats);
                    LOG_INFO(L"Work load reset by user");
                    saveFatigueState();
                }
                if (state->calibrate_request.exchange(false)) {
                    state->calib_status.store(3);
                    LOG_WARN(L"Calibration failed: inference run failed");
                }
                state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::INFERENCE_ERROR));
                SetLastErrorTelemetry(state, ERROR_GEN_FAILURE, L"Inference run failed");
                AcquireSRWLockExclusive(&state->telemetry_lock);
                state->telemetry.camera_status = static_cast<int>(capture);
                state->telemetry.capture_ms = captureMs;
                state->telemetry.inference_ms = inferenceMs;
                state->telemetry.last_sample_tick_ms = GetTickCount64();
                ReleaseSRWLockExclusive(&state->telemetry_lock);
                if (g_hwnd != nullptr) {
                    (void)PostMessageW(g_hwnd, kStatusMessage, 0, 0);
                }
                continue;
            }

            state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::RUNNING));

            // 将 letterbox 输入空间中的关键点映射回原始画面归一化坐标
            if (transform.content_width > 0 && transform.content_height > 0) {
                for (int k = 0; k < EG_INFERENCE_KEYPOINTS; ++k) {
                    const float px = keypoints[k][1] * 192.0f;
                    const float py = keypoints[k][0] * 192.0f;
                    float nx = (px - static_cast<float>(transform.content_x)) /
                               static_cast<float>(transform.content_width);
                    float ny = (py - static_cast<float>(transform.content_y)) /
                               static_cast<float>(transform.content_height);
                    nx = nx < 0.0f ? 0.0f : (nx > 1.0f ? 1.0f : nx);
                    ny = ny < 0.0f ? 0.0f : (ny > 1.0f ? 1.0f : ny);
                    keypoints[k][1] = nx;
                    keypoints[k][0] = ny;
                }
            }

            float displayKeypoints[7][3] = {};
            for (int i = 0; i < 7; ++i) {
                const int k = kKeypointIndices[i];
                displayKeypoints[i][0] = keypoints[k][1];
                displayKeypoints[i][1] = keypoints[k][0];
                displayKeypoints[i][2] = keypoints[k][2];
            }

            PoseDescriptor pose = {};
            Posture_ComputeDescriptor(keypoints, &pose);
            PresenceResult presence = Presence_Evaluate(keypoints);
            SecureZeroMemory(keypoints, sizeof(keypoints));
            const bool poseUsable = Posture_IsUsable(&pose);
            // 画面异常（过曝/全黑）时不能当作“不在位证据”：按中间区间处理，
            // 保持原状态（避免过曝瞬态误触发离席恢复）。
            const bool lowLight = averageLuma < EG_PRESENCE_MIN_SAMPLE_LUMA ||
                                  averageLuma > EG_PRESENCE_MAX_SAMPLE_LUMA;
            if (lowLight) {
                presence.evidence = PRESENCE_EVIDENCE_NONE;
            }

            // dt 使用两帧的真实抓拍时间差（约 EG_SAMPLE_PAIR_HOLD_MS），
            // 暂停恢复后首帧使用当前周期，不补偿暂停时长。
            float dtSec = static_cast<float>(currentIntervalSec);
            if (lastFrameTickMs != 0 && frameTickMs > lastFrameTickMs) {
                const double elapsedSec =
                    static_cast<double>(frameTickMs - lastFrameTickMs) / 1000.0;
                const double maxDt = static_cast<double>(currentIntervalSec) + 5.0;
                dtSec = static_cast<float>(std::clamp(elapsedSec, 0.5, maxDt));
            }
            lastFrameTickMs = frameTickMs;

            if (state->reset_request.exchange(false)) {
                FatigueFSM_Reset(&fsm);
                Posture_Reset(&postureAnalyzer);
                WorkStats_OnReset(&stats);
                LOG_INFO(L"Work load reset by user");
                saveFatigueState();
            }
            if (state->calibrate_request.exchange(false)) {
                // 多帧统计校准：只接受持续稳定且通过姿态质量门控的样本。
                if (poseUsable) {
                    CalibrationAccumulator_Add(&calibration, pose);
                    if (CalibrationAccumulator_IsConsistent(&calibration) &&
                        calibration.frames >= kCalibrationMinFrames) {
                        float shoulderBaseline = 0.0f;
                        float neckBaseline = 0.0f;
                        CalibrationAccumulator_Mean(&calibration, &shoulderBaseline, &neckBaseline);
                        Posture_SetBaseline(&postureAnalyzer, shoulderBaseline, neckBaseline);
                        const bool saved = Config_WriteBaseline(shoulderBaseline, neckBaseline);
                        state->calib_status.store(saved ? 2 : 4);
                        AcquireSRWLockExclusive(&state->calib_lock);
                        state->has_baseline = true;
                        state->baseline_pose.shoulder_width_px = shoulderBaseline;
                        state->baseline_pose.nose_to_shoulder_dy = neckBaseline;
                        ReleaseSRWLockExclusive(&state->calib_lock);
                        if (saved) {
                            LOG_INFO(L"Calibration baseline saved: shoulder=%.4f neck=%.4f frames=%d",
                                     shoulderBaseline, neckBaseline, calibration.frames);
                        } else {
                            LOG_ERROR(L"Calibration baseline computed but config save failed");
                        }
                        CalibrationAccumulator_Reset(&calibration);
                    } else if (calibration.frames >= kCalibrationMaxFrames) {
                        state->calib_status.store(3);
                        LOG_WARN(L"Calibration failed: unstable samples (frames=%d)",
                                 calibration.frames);
                        CalibrationAccumulator_Reset(&calibration);
                    }
                } else if (presence.evidence == PRESENCE_EVIDENCE_PRESENT) {
                    // 人在位但姿态暂不可用：保留已收集的稳定样本，等待下一帧。
                } else {
                    state->calib_status.store(3);
                    LOG_WARN(L"Calibration failed: no present person (evidence=%d luma=%.1f)",
                             (int)presence.evidence, averageLuma);
                    CalibrationAccumulator_Reset(&calibration);
                }
            }

            PostureFlags postureFlags = {};
            const bool postureAvailable = poseUsable;
            if (postureAvailable) {
                Posture_Analyze(&postureAnalyzer, &pose, &postureFlags);
            } else {
                Posture_ClearTransient(&postureAnalyzer);
                postureFlags = postureAnalyzer.last_flags;
            }

            FsmState fsmState = FSM_NORMAL_WORK;
            (void)FatigueFSM_Update(&fsm, presence.evidence,
                                    postureAvailable ? &postureFlags : nullptr, dtSec, &fsmState);
            const PresenceState confirmedPresence = FatigueFSM_GetPresence(&fsm);
            if (confirmedPresence == PRESENCE_PRESENT && postureAvailable) {
                postureAnalyzer.last_flags = postureFlags;
            }
            state->current_state.store(static_cast<AppState>(fsmState));

            const float score = FatigueFSM_GetScore(&fsm);
            state->fatigue_score.store(score);
            state->reminder_active.store(fsm.load.reminder_active);
            const bool reminderFired = fsm.load.reminder_fired;
            const bool poorPosture = postureAvailable && Posture_IsAnyFlag(&postureFlags);
            WorkStats_OnSample(&stats, dtSec, confirmedPresence, poorPosture, score, reminderFired);
            if (reminderFired) {
                LOG_INFO(L"Reminder triggered (count today=%u)", stats.reminder_count);
            }
            (void)WorkStats_Save(&stats);
            publishStats();

            {
                AcquireSRWLockExclusive(&state->telemetry_lock);
                Telemetry& t = state->telemetry;
                t.camera_status = static_cast<int>(capture);
                t.avg_luma = averageLuma;
                t.capture_ms = captureMs;
                t.inference_ms = inferenceMs;
                t.shoulder_width = pose.shoulder_width;
                t.neck_dy = pose.neck_dy;
                t.center_x = pose.center_x;
                t.center_y = pose.center_y;
                t.avg_confidence = pose.avg_confidence;
                t.present = confirmedPresence == PRESENCE_PRESENT;
                t.presence_state = static_cast<int>(confirmedPresence);
                t.presence_confidence = presence.confidence;
                t.pose_usable = poseUsable;
                t.leaning = postureFlags.leaning;
                t.head_down = postureFlags.head_down;
                t.static_posture = postureFlags.static_posture;
                t.low_light = lowLight;
                for (int i = 0; i < 7; ++i) {
                    t.keypoints[i].x = displayKeypoints[i][0];
                    t.keypoints[i].y = displayKeypoints[i][1];
                    t.keypoints[i].score = displayKeypoints[i][2];
                }
                t.last_sample_tick_ms = GetTickCount64();
                ReleaseSRWLockExclusive(&state->telemetry_lock);
            }

            const AppState currentAppState = state->current_state.load();
            if (currentAppState != previousState) {
                LOG_INFO(L"State transition: %d -> %d (score=%.1f)", (int)previousState,
                         (int)currentAppState, score);
                previousState = currentAppState;
            }

            LOG_INFO(L"采样完成：感知 %ls，状态 %ls，工作负荷 %.1f，置信度 %.2f，采集 %.1f ms，推理 %.1f ms",
                     PresenceText(confirmedPresence), AppStateText(currentAppState), score,
                     pose.avg_confidence, captureMs, inferenceMs);

            LOG_DEBUG(L"Sample: frame=%d/2 dt=%.1f state=%d presence=%ls evidence=%ls P=%.3f geom=%d "
                      L"load=%.1f luma=%.1f conf=%.2f usable=%d W=%.3f D=%.3f "
                      L"flags(L=%d H=%d S=%d) capMs=%.1f infMs=%.1f dump=%ls "
                      L"kp(nose=%.2f Lear=%.2f Rear=%.2f Lsh=%.2f Rsh=%.2f Lwr=%.2f Rwr=%.2f) "
                      L"kpxy(nose=%.3f/%.3f Lear=%.3f/%.3f Rear=%.3f/%.3f "
                      L"Lsh=%.3f/%.3f Rsh=%.3f/%.3f)",

                      frameIndex + 1, dtSec,
                      (int)fsmState, PresenceText(confirmedPresence),
                      EvidenceText(presence.evidence),
                      presence.confidence, presence.geometry_ok ? 1 : 0,
                      score, averageLuma,
                      pose.avg_confidence, poseUsable ? 1 : 0, pose.shoulder_width, pose.neck_dy,
                      postureFlags.leaning ? 1 : 0, postureFlags.head_down ? 1 : 0,
                      postureFlags.static_posture ? 1 : 0, captureMs, inferenceMs,
                      dumpedName != nullptr ? dumpedName : L"-",
                      displayKeypoints[0][2], displayKeypoints[1][2], displayKeypoints[2][2],
                      displayKeypoints[3][2], displayKeypoints[4][2],
                      displayKeypoints[5][2], displayKeypoints[6][2],
                      displayKeypoints[0][1], displayKeypoints[0][0],
                      displayKeypoints[1][1], displayKeypoints[1][0],
                      displayKeypoints[2][1], displayKeypoints[2][0],
                      displayKeypoints[3][1], displayKeypoints[3][0],
                      displayKeypoints[4][1], displayKeypoints[4][0]);
            if (g_hwnd != nullptr) {
                (void)PostMessageW(g_hwnd, kStatusMessage, 0,
                                   static_cast<LPARAM>(currentAppState));
            }
        }

        // 自适应采样周期：已确认离位或长时间无键鼠输入时降低采样频率，
        // 减少无意义的相机开启（在岗仍按基础周期 EG_SAMPLE_DEFAULT_INTERVAL_SEC）。
        const PresenceState confirmedNow = FatigueFSM_GetPresence(&fsm);
        currentIntervalSec = SamplePolicy_NextIntervalSec(
            config->sample_interval_sec, confirmedNow, GetInputIdleMs());
        {
            AcquireSRWLockExclusive(&state->telemetry_lock);
            state->telemetry.sample_interval_sec = currentIntervalSec;
            ReleaseSRWLockExclusive(&state->telemetry_lock);
        }
        if (!waitNextCycle(cycleStart)) {
            break;
        }
    }

    saveFatigueState();
    (void)WorkStats_Save(&stats);
    Inference_Shutdown();
    Camera_ShutdownSubsystem();
    state->runtime_status.store(static_cast<uint8_t>(RuntimeStatus::STOPPED));
    LOG_INFO(L"Worker thread stopped");
    return 0;
}

void UpdateOverlayFrame()
{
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
    const bool overlayVisible = Overlay_IsVisible();
    bool fullscreenBlocked = false;

    // 提醒带迟滞：由 WorkLoadEngine 的 reminder_active 决定触发/解除，
    // 不因每次采样重新计算，也不因离席恢复中短暂停顿而闪灭。
    const bool wantReminder = reminderActive && !awayResting && !userPaused && !systemSuspended;
    const float scoreForGlow = score < 100.0f ? 100.0f : score;

    // Only query when hidden: once our fullscreen layered windows are visible,
    // SHQueryUserNotificationState can report QUNS_BUSY for our own overlay and
    // would otherwise hide it immediately in a feedback loop.
    if (!isTest && wantReminder && !meetingBusy && !overlayVisible && g_overlayAvailable) {
        QUERY_USER_NOTIFICATION_STATE notificationState = QUNS_NOT_PRESENT;
        if (SUCCEEDED(SHQueryUserNotificationState(&notificationState))) {
            if (notificationState == QUNS_RUNNING_D3D_FULL_SCREEN ||
                notificationState == QUNS_PRESENTATION_MODE ||
                notificationState == QUNS_BUSY) {
                fullscreenBlocked = true;
                const ULONGLONG now = GetTickCount64();
                if (now - g_lastFullscreenLogTick >= kFullscreenLogIntervalMs) {
                    g_lastFullscreenLogTick = now;
                    LOG_INFO(L"Overlay suppressed by fullscreen state: %d",
                             static_cast<int>(notificationState));
                }
            }
        }
    }

    // 提醒带迟滞：由 WorkLoadEngine 的 reminder_active 决定触发/解除。
    // 传入虚高分数让 OverlayShouldShowReminder 只负责测试模式/暂停/全屏等开关，
    // 避免把迟滞状态重新降级成“按分数判断”。
    const bool active = OverlayShouldShowReminder(
        wantReminder ? 100.0f : 0.0f, preview, solid,
        userPaused, systemSuspended, meetingBusy, fullscreenBlocked);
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
        if (g_animationTimerId != 0) {
            (void)KillTimer(g_hwnd, g_animationTimerId);
            g_animationTimerId = 0;
            LOG_INFO(L"Overlay animation timer stopped");
        }
        const bool wasVisible = Overlay_IsVisible();
        const ULONGLONG start = GetTickCount64();
        Overlay_Update(false, score, 0.0f, 0, 0, 0, 0);
        const float elapsed = static_cast<float>(GetTickCount64() - start);
        if (wasVisible) {
            LOG_INFO(L"Overlay hidden");
        }
        UpdateOverlayTelemetry(&g_state, elapsed, false, suppressed, Overlay_GetMonitorCount());
        return;
    }
    if (g_animationTimerId == 0) {
        g_animationTimerId = SetTimer(g_hwnd, kAnimationTimer, 33, nullptr);
        LOG_INFO(L"Overlay animation timer started (id=%llu)",
                 static_cast<unsigned long long>(g_animationTimerId));
    }

    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count();
    const float breath = static_cast<float>(
        (1.0 + std::sin(2.0 * kPi * 0.4 * seconds)) * 0.5);

    const EdgeGlowConfig* config = Config_Get();
    const int rgb = config->glow_color_rgb;
    const COLORREF color = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);

    const bool wasVisible = Overlay_IsVisible();
    const ULONGLONG start = GetTickCount64();
    Overlay_Update(true, scoreForGlow, breath, color,
                   config->min_width_px, config->max_width_px, config->max_alpha,
                   solid ? OverlayRenderMode::SolidRed : OverlayRenderMode::Normal);
    const float elapsed = static_cast<float>(GetTickCount64() - start);
    if (!wasVisible) {
        LOG_INFO(L"Overlay activated (mode=%ls score=%.1f monitors=%d)",
                 solid ? L"SolidRed" : L"Normal", scoreForGlow, Overlay_GetMonitorCount());
    }
    UpdateOverlayTelemetry(&g_state, elapsed, true, false, Overlay_GetMonitorCount());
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
    case WM_DISPLAYCHANGE:
        LOG_INFO(L"WM_DISPLAYCHANGE received; rebuilding overlay monitors");
        Overlay_RebuildMonitors(g_hinstance);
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
        LOG_INFO(L"Process DPI awareness enabled");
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
            const wchar_t* message =
                activated
                    ? EdgeGlow_Text(L"EdgeGlow 已在运行，已为你打开现有实例的状态面板。",
                                    L"EdgeGlow is already running. The status panel has been opened.")
                    : EdgeGlow_Text(L"EdgeGlow 已在运行，请稍候查看系统托盘图标。",
                                    L"EdgeGlow is already running. Check the system tray.");
            (void)MessageBoxW(nullptr, message, L"EdgeGlow",
                              MB_OK | MB_ICONINFORMATION | MB_SETFOREGROUND);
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
    LOG_INFO(L"Built-in rhythm: work=%ds rest=%ds",
             EG_WORK_DURATION_SEC, EG_REST_DURATION_SEC);
    LOG_INFO(L"Paths: ini=%ls log=%ls", Config_GetIniPath(), Log_GetCurrentFilePath());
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
    // Debug shortcut: EdgeGlow.exe --preview opens the skeleton preview on start.
    if (wcsstr(GetCommandLineW(), L"--preview") != nullptr) {
        PreviewWindow_Show();
    }

    g_overlayAvailable = Overlay_Init(hInstance);
    if (!g_overlayAvailable) {
        LOG_ERROR(L"Overlay initialization failed (monitors=%d); glow will not be shown",
                  Overlay_GetMonitorCount());
        SetLastErrorTelemetry(&g_state, ERROR_GEN_FAILURE, L"Overlay initialization failed");
    } else {
        LOG_INFO(L"Overlay ready (monitors=%d)", Overlay_GetMonitorCount());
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
