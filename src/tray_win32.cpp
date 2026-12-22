#include "tray_win32.h"

#include "config.h"
#include "resource.h"
#include "shared_state.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwchar>

#include <shellapi.h>
#include <wtsapi32.h>

namespace {

const UINT kTrayIconId = 1;

const UINT kCmdStatus = 1;
const UINT kCmdCalibrate = 2;
const UINT kCmdTestGlow = 3;
const UINT kCmdReset = 4;
const UINT kCmdPause30 = 5;
const UINT kCmdPause60 = 6;
const UINT kCmdResume = 7;
const UINT kCmdAutoStart = 8;
const UINT kCmdExit = 9;

const UINT_PTR kTimerTestGlow = 1001;
const UINT_PTR kTimerCalibrateDelay = 1002;

const long long kPause30Sec = 30LL * 60LL;
const long long kPause60Sec = 60LL * 60LL;

const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValue = L"EdgeGlow";

NOTIFYICONDATAW g_nid = {};
bool g_iconAdded = false;
SharedState* g_state = nullptr;
wchar_t g_statusText[128] = L"EdgeGlow 运行中";

std::atomic<bool> g_userPaused{false};
std::atomic<long long> g_pauseUntilTicks{0};
std::atomic<bool> g_systemSuspended{false};
std::atomic<long long> g_suspendTicks{0};

long long NowTicks()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool IsAutoStartEnabled()
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t value[2048] = {};
    DWORD size = sizeof(value);
    const LONG result = RegQueryValueExW(key, kRunValue, nullptr, nullptr,
                                         reinterpret_cast<BYTE*>(value), &size);
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

void SetAutoStartEnabled(bool enable)
{
    HKEY key = nullptr;
    const LONG opened = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr,
                                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE,
                                        nullptr, &key, nullptr);
    if (opened != ERROR_SUCCESS) {
        return;
    }

    if (enable) {
        wchar_t modulePath[MAX_PATH] = {};
        const DWORD length = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
        if (length > 0 && length < MAX_PATH) {
            wchar_t command[MAX_PATH + 4] = {};
            (void)swprintf(command, MAX_PATH + 4, L"\"%s\"", modulePath);
            const DWORD bytes = static_cast<DWORD>((wcslen(command) + 1) * sizeof(wchar_t));
            (void)RegSetValueExW(key, kRunValue, 0, REG_SZ,
                                 reinterpret_cast<const BYTE*>(command), bytes);
        }
    } else {
        (void)RegDeleteValueW(key, kRunValue);
    }
    RegCloseKey(key);
}

void RefreshTooltip()
{
    if (!g_iconAdded) {
        return;
    }
    NOTIFYICONDATAW tip = g_nid;
    tip.uFlags = NIF_TIP;
    (void)swprintf(tip.szTip, 128, L"%s", g_statusText);
    (void)Shell_NotifyIconW(NIM_MODIFY, &tip);
}

void ShowTrayMenu(HWND hwnd)
{
    POINT point = {};
    if (!GetCursorPos(&point)) {
        return;
    }

    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    (void)AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, kCmdStatus, g_statusText);
    (void)AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    (void)AppendMenuW(menu, MF_STRING, kCmdCalibrate, L"校准标准坐姿");
    (void)AppendMenuW(menu, MF_STRING, kCmdTestGlow, L"测试边缘红光 (3秒)");
    (void)AppendMenuW(menu, MF_STRING, kCmdReset, L"重置当前疲劳值");

    HMENU pauseMenu = CreatePopupMenu();
    if (pauseMenu != nullptr) {
        (void)AppendMenuW(pauseMenu, MF_STRING, kCmdPause30, L"暂停 30 分钟");
        (void)AppendMenuW(pauseMenu, MF_STRING, kCmdPause60, L"暂停 1 小时");
        (void)AppendMenuW(pauseMenu, MF_SEPARATOR, 0, nullptr);
        (void)AppendMenuW(pauseMenu, MF_STRING, kCmdResume, L"恢复运行");
        (void)AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(pauseMenu), L"暂停提醒");
    }

    (void)AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    (void)AppendMenuW(menu, IsAutoStartEnabled() ? MF_CHECKED : MF_UNCHECKED,
                      kCmdAutoStart, L"开机自动启动");
    (void)AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    (void)AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");

    (void)SetForegroundWindow(hwnd);
    (void)TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                           point.x, point.y, hwnd, nullptr);
    (void)PostMessageW(hwnd, WM_NULL, 0, 0);
    (void)DestroyMenu(menu);
}

} // namespace

void Tray_Init(HWND hwnd, HINSTANCE hInst, SharedState* state)
{
    (void)hInst;
    g_state = state;
    g_iconAdded = false;

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = kTrayIconId;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = EG_TRAY_MESSAGE;
    g_nid.hIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    (void)swprintf(g_nid.szTip, 128, L"%s", g_statusText);

    g_iconAdded = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    (void)WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION);
}

void Tray_Shutdown(HWND hwnd)
{
    (void)WTSUnRegisterSessionNotification(hwnd);
    if (g_iconAdded) {
        (void)Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_iconAdded = false;
    }
    g_state = nullptr;
}

void Tray_OnTrayIconMessage(HWND hwnd, LPARAM lParam)
{
    if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
        ShowTrayMenu(hwnd);
    }
}

void Tray_OnCommand(HWND hwnd, WPARAM wParam, SharedState* state)
{
    switch (LOWORD(wParam)) {
    case kCmdCalibrate:
        // 延迟 2 秒等待用户摆好标准坐姿，再由 Worker 线程采样。
        (void)SetTimer(hwnd, kTimerCalibrateDelay, 2000, nullptr);
        break;
    case kCmdTestGlow:
        state->test_glow_active.store(true);
        (void)SetTimer(hwnd, kTimerTestGlow, 3000, nullptr);
        break;
    case kCmdReset:
        state->reset_request.store(true);
        break;
    case kCmdPause30:
    case kCmdPause60: {
        const long long seconds = (LOWORD(wParam) == kCmdPause30) ? kPause30Sec : kPause60Sec;
        g_pauseUntilTicks.store(NowTicks() + seconds);
        g_userPaused.store(true);
        state->current_state.store(AppState::PAUSED_MANUAL);
        break;
    }
    case kCmdResume:
        g_pauseUntilTicks.store(0);
        g_userPaused.store(false);
        state->current_state.store(AppState::NORMAL_WORK);
        break;
    case kCmdAutoStart:
        SetAutoStartEnabled(!IsAutoStartEnabled());
        break;
    case kCmdExit:
        state->is_running.store(false);
        (void)PostMessageW(hwnd, WM_CLOSE, 0, 0);
        break;
    default:
        break;
    }
}

void Tray_OnTimer(HWND hwnd, WPARAM wParam, SharedState* state)
{
    if (wParam == kTimerTestGlow) {
        (void)KillTimer(hwnd, kTimerTestGlow);
        state->test_glow_active.store(false);
    } else if (wParam == kTimerCalibrateDelay) {
        (void)KillTimer(hwnd, kTimerCalibrateDelay);
        state->calibrate_request.store(true);
    }
}

void Tray_OnSessionChange(HWND hwnd, WPARAM wParam, SharedState* state)
{
    (void)hwnd;
    switch (LOWORD(wParam)) {
    case WTS_SESSION_LOCK:
        g_suspendTicks.store(NowTicks());
        g_systemSuspended.store(true);
        state->current_state.store(AppState::PAUSED_SYSTEM);
        break;
    case WTS_SESSION_UNLOCK: {
        const long long elapsed = NowTicks() - g_suspendTicks.load();
        if (g_systemSuspended.load() &&
            elapsed >= static_cast<long long>(Config_Get()->rest_duration_sec)) {
            state->reset_request.store(true);
        }
        g_systemSuspended.store(false);
        state->current_state.store(AppState::NORMAL_WORK);
        break;
    }
    default:
        break;
    }
}

bool Tray_OnPowerBroadcast(HWND hwnd, WPARAM wParam, SharedState* state)
{
    (void)hwnd;
    switch (wParam) {
    case PBT_APMSUSPEND:
        g_suspendTicks.store(NowTicks());
        g_systemSuspended.store(true);
        state->current_state.store(AppState::PAUSED_SYSTEM);
        return TRUE;
    case PBT_APMRESUMEAUTOMATIC: {
        const long long elapsed = NowTicks() - g_suspendTicks.load();
        if (g_systemSuspended.load() &&
            elapsed >= static_cast<long long>(Config_Get()->rest_duration_sec)) {
            state->reset_request.store(true);
        }
        g_systemSuspended.store(false);
        state->current_state.store(AppState::NORMAL_WORK);
        return TRUE;
    }
    default:
        return TRUE;
    }
}

bool Tray_IsUserPaused()
{
    if (!g_userPaused.load()) {
        return false;
    }
    if (NowTicks() >= g_pauseUntilTicks.load()) {
        g_userPaused.store(false);
        if (g_state != nullptr) {
            g_state->current_state.store(AppState::NORMAL_WORK);
        }
        return false;
    }
    return true;
}

void Tray_UpdateStatusText(float score, const wchar_t* posture)
{
    const int percent = static_cast<int>(score > 0.0f ? score : 0.0f);
    (void)swprintf(g_statusText, 128, L"EdgeGlow 运行中 | 疲劳度: %d%% | 姿态: %s",
                   percent, posture == nullptr ? L"未知" : posture);
    RefreshTooltip();
}
