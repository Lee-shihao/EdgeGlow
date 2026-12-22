#include "shared_state.h"

#include "camera_mf.h"
#include "config.h"
#include "fatigue_fsm.h"
#include "inference.h"
#include "overlay_win32.h"
#include "resource.h"
#include "tray_win32.h"

#include <objbase.h>
#include <gdiplus.h>
#include <shellapi.h>

#include <process.h>

#include <chrono>
#include <cmath>

using namespace Gdiplus;

namespace {

const wchar_t* kWindowClass = L"EdgeGlowMainWindow";
const UINT kStatusMessage = WM_APP + 2;
const UINT_PTR kAnimationTimer = 2001;
const double kPi = 3.14159265358979323846;

SharedState g_state;
HWND g_hwnd = nullptr;
HINSTANCE g_hinstance = nullptr;
HANDLE g_workerThread = nullptr;
UINT_PTR g_animationTimerId = 0;
ULONG_PTR g_gdiplusToken = 0;

alignas(32) uint8_t g_frame[192 * 192 * 3] = {};

const wchar_t* PostureText(AppState state)
{
    switch (state) {
    case AppState::NORMAL_WORK:        return L"良好";
    case AppState::SLOUCHING:          return L"不良姿态";
    case AppState::AWAY_RESTING:       return L"已离开";
    case AppState::PAUSED_MANUAL:      return L"手动暂停";
    case AppState::PAUSED_MEETING:     return L"会议占用";
    case AppState::PAUSED_SYSTEM:      return L"系统挂起";
    case AppState::LOW_LIGHT_FALLBACK: return L"暗光计时";
    default:                           return L"未知";
    }
}

unsigned __stdcall WorkerThread(void* parameter)
{
    SharedState* state = static_cast<SharedState*>(parameter);
    const EdgeGlowConfig* config = Config_Get();

    (void)Camera_InitSubsystem();
    if (!Inference_Init()) {
        return 0;
    }

    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, static_cast<float>(config->work_duration_sec),
                    static_cast<float>(config->rest_duration_sec));
    if (config->has_baseline) {
        FatigueFSM_SetBaseline(&fsm, config->base_shoulder_width, config->base_neck_dy);
    }

    HANDLE timer = CreateWaitableTimerW(nullptr, TRUE, nullptr);
    if (timer == nullptr) {
        Inference_Shutdown();
        Camera_ShutdownSubsystem();
        return 0;
    }

    LARGE_INTEGER due = {};
    due.QuadPart = -static_cast<LONGLONG>(config->sample_interval_sec) * 10000000LL;
    (void)SetWaitableTimer(timer, &due, config->sample_interval_sec * 1000,
                           nullptr, nullptr, FALSE);

    float keypoints[EG_INFERENCE_KEYPOINTS][3] = {};
    const float dt = static_cast<float>(config->sample_interval_sec);

    while (state->is_running.load()) {
        (void)WaitForSingleObject(timer, INFINITE);
        if (!state->is_running.load()) {
            break;
        }
        if (Tray_IsUserPaused() ||
            state->current_state.load() == AppState::PAUSED_SYSTEM) {
            continue;
        }

        float averageLuma = 0.0f;
        const CaptureStatus capture = Camera_CaptureFrame192(g_frame, &averageLuma);
        if (capture == CaptureStatus::DEVICE_BUSY) {
            state->current_state.store(AppState::PAUSED_MEETING);
            SecureZeroMemory(g_frame, sizeof(g_frame));
            continue;
        }
        if (capture != CaptureStatus::SUCCESS) {
            SecureZeroMemory(g_frame, sizeof(g_frame));
        }

        SecureZeroMemory(keypoints, sizeof(keypoints));
        float averageConfidence = 0.0f;
        const bool inferred = Inference_Run(g_frame, keypoints, &averageConfidence);
        SecureZeroMemory(g_frame, sizeof(g_frame));
        if (!inferred) {
            continue;
        }

        PoseDescriptor pose = {};
        FatigueFSM_ComputePose(keypoints, &pose);
        SecureZeroMemory(keypoints, sizeof(keypoints));

        if (state->calibrate_request.exchange(false)) {
            if (pose.present) {
                FatigueFSM_SetBaseline(&fsm, pose.shoulder_width, pose.neck_dy);
                (void)Config_WriteBaseline(pose.shoulder_width, pose.neck_dy);
            }
        }
        if (state->reset_request.exchange(false)) {
            FatigueFSM_Reset(&fsm);
        }

        FsmState fsmState = FSM_NORMAL_WORK;
        if (averageLuma < 25.0f && averageConfidence < 0.40f) {
            FatigueFSM_TickLowLight(&fsm, dt, &fsmState);
            state->current_state.store(AppState::LOW_LIGHT_FALLBACK);
        } else {
            (void)FatigueFSM_Update(&fsm, &pose, dt, &fsmState);
            state->current_state.store(static_cast<AppState>(fsmState));
        }

        state->fatigue_score.store(FatigueFSM_GetScore(&fsm));
        if (g_hwnd != nullptr) {
            (void)PostMessageW(g_hwnd, kStatusMessage, 0,
                               static_cast<LPARAM>(state->current_state.load()));
        }
    }

    (void)CloseHandle(timer);
    Inference_Shutdown();
    Camera_ShutdownSubsystem();
    return 0;
}

void UpdateOverlayFrame()
{
    const float score = g_state.fatigue_score.load();
    const bool preview = g_state.test_glow_active.load();
    bool active = preview || score >= 100.0f;

    QUERY_USER_NOTIFICATION_STATE notificationState = QUNS_NOT_PRESENT;
    if (active && !preview &&
        SUCCEEDED(SHQueryUserNotificationState(&notificationState))) {
        if (notificationState == QUNS_RUNNING_D3D_FULL_SCREEN ||
            notificationState == QUNS_PRESENTATION_MODE ||
            notificationState == QUNS_BUSY) {
            active = false;
        }
    }

    if (!active) {
        if (g_animationTimerId != 0) {
            (void)KillTimer(g_hwnd, g_animationTimerId);
            g_animationTimerId = 0;
        }
        Overlay_Update(false, score, 0.0f, 0, 0, 0, 0);
        return;
    }

    if (g_animationTimerId == 0) {
        g_animationTimerId = SetTimer(g_hwnd, kAnimationTimer, 33, nullptr);
    }

    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now().time_since_epoch())
                               .count();
    const float breath = static_cast<float>(
        (1.0 + std::sin(2.0 * kPi * 0.4 * seconds)) * 0.5);

    const EdgeGlowConfig* config = Config_Get();
    const int rgb = config->glow_color_rgb;
    const COLORREF color = RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);

    Overlay_Update(true, score, breath, color,
                   config->min_width_px, config->max_width_px, config->max_alpha);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case EG_TRAY_MESSAGE:
        Tray_OnTrayIconMessage(hwnd, lParam);
        return 0;
    case kStatusMessage:
        Tray_UpdateStatusText(g_state.fatigue_score.load(),
                              PostureText(static_cast<AppState>(lParam)));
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
        Overlay_RebuildMonitors(g_hinstance);
        return 0;
    case WM_CLOSE:
        g_state.is_running.store(false);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    default:
        return DefWindowProcW(hwnd, message, wParam, lParam);
    }
}

} // namespace

int EdgeGlowMain(HINSTANCE hInstance)
{
    g_hinstance = hInstance;

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    GdiplusStartupInput gdiplusInput;
    gdiplusInput.GdiplusVersion = 1;
    gdiplusInput.DebugEventCallback = nullptr;
    gdiplusInput.SuppressBackgroundThread = FALSE;
    gdiplusInput.SuppressExternalCodecs = FALSE;
    (void)GdiplusStartup(&g_gdiplusToken, &gdiplusInput, nullptr);

    Config_Init();

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProc;
    windowClass.hInstance = hInstance;
    windowClass.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    windowClass.hIconSm = windowClass.hIcon;
    windowClass.lpszClassName = kWindowClass;
    if (RegisterClassExW(&windowClass) == 0) {
        GdiplusShutdown(g_gdiplusToken);
        if (SUCCEEDED(comResult)) {
            CoUninitialize();
        }
        return 1;
    }

    g_hwnd = CreateWindowExW(0, kWindowClass, L"EdgeGlow", WS_POPUP,
                             0, 0, 1, 1, nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        GdiplusShutdown(g_gdiplusToken);
        if (SUCCEEDED(comResult)) {
            CoUninitialize();
        }
        return 1;
    }

    Tray_Init(g_hwnd, hInstance, &g_state);
    (void)Overlay_Init(hInstance);

    unsigned threadId = 0;
    g_workerThread = reinterpret_cast<HANDLE>(
        _beginthreadex(nullptr, 0, WorkerThread, &g_state, 0, &threadId));

    MSG message = {};
    BOOL result = 0;
    while ((result = GetMessageW(&message, nullptr, 0, 0)) != 0) {
        if (result == -1) {
            break;
        }
        (void)TranslateMessage(&message);
        (void)DispatchMessageW(&message);
    }

    g_state.is_running.store(false);
    if (g_workerThread != nullptr) {
        (void)WaitForSingleObject(g_workerThread, INFINITE);
        (void)CloseHandle(g_workerThread);
        g_workerThread = nullptr;
    }

    if (g_animationTimerId != 0) {
        (void)KillTimer(g_hwnd, g_animationTimerId);
        g_animationTimerId = 0;
    }
    Tray_Shutdown(g_hwnd);
    Overlay_Shutdown();
    (void)DestroyWindow(g_hwnd);
    GdiplusShutdown(g_gdiplusToken);
    if (SUCCEEDED(comResult)) {
        CoUninitialize();
    }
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
