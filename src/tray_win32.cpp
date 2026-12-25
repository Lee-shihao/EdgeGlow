#include "tray_win32.h"

#include "config.h"
#include "overlay_math.h"
#include "debug_dump.h"
#include "diagnostics.h"
#include "donation_window.h"
#include "fatigue_fsm.h"
#include "logger/logger.h"
#include "localization.h"
#include "resource.h"
#include "tray_menu.h"
#include "update_check.h"
#include "version.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cwchar>
#include <string>

#include <process.h>
#include <shellapi.h>
#include <wtsapi32.h>

namespace {

const UINT kTrayIconId = 1;

const UINT_PTR kTimerTestGlow = 1001;
const UINT_PTR kTimerCalibrateDelay = 1002;
const UINT_PTR kTimerTestSolid = 1003;

const long long kPause30Sec = 30LL * 60LL;
const long long kPause60Sec = 60LL * 60LL;

const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kRunValue = L"EdgeGlow";

NOTIFYICONDATAW g_nid = {};
bool g_iconAdded = false;
HICON g_trayIcon = nullptr;
bool g_trayIconOwned = false;
SharedState* g_state = nullptr;
wchar_t g_statusText[128] = L"EdgeGlow";
float g_lastScore = 0.0f;
std::wstring g_lastPosture = L"";
RuntimeStatus g_lastRuntime = RuntimeStatus::STARTING;
bool g_lastMock = false;

std::atomic<bool> g_userPaused{false};
std::atomic<long long> g_pauseUntilTicks{0};
std::atomic<bool> g_systemSuspended{false};
std::atomic<long long> g_suspendTicks{0};

HANDLE g_updateStopEvent = nullptr;
HANDLE g_updateManualEvent = nullptr;
HANDLE g_updateThread = nullptr;
std::atomic<bool> g_autoCheckUpdate{false};

enum class UpdateState { Idle, Downloading, Ready, Failed };
UpdateState g_updateState = UpdateState::Idle;
std::wstring g_latestVersion;
std::wstring g_downloadedVersion;
std::wstring g_updateInstallerPath;
std::wstring g_notifiedVersion;

struct UpdateNotice {
    enum class Kind { Available, Downloaded, Failed, UpToDate };
    Kind kind = Kind::UpToDate;
    bool manual = false;
    std::string version;
    std::wstring path;
    std::wstring error;
};

constexpr ULONGLONG kUpdateFirstDelayMs = 15000;
constexpr ULONGLONG kUpdateIntervalMs = 24ULL * 3600 * 1000;

std::wstring Utf8ToWide(const std::string& text)
{
    if (text.empty()) {
        return std::wstring();
    }
    const int len = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (len <= 1) {
        return std::wstring();
    }
    std::wstring wide(static_cast<size_t>(len) - 1, L'\0');
    (void)MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &wide[0], len);
    return wide;
}

std::wstring CurrentExeDirectory()
{
    wchar_t modulePath[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) {
        return std::wstring();
    }
    std::wstring path(modulePath, len);
    const size_t slash = path.find_last_of(L'\\');
    if (slash == std::wstring::npos) {
        return std::wstring();
    }
    return path.substr(0, slash);
}

bool IsPortableInstall()
{
    const std::wstring dir = CurrentExeDirectory();
    if (dir.empty()) {
        return false;
    }
    const std::wstring marker = dir + L"\\portable.version";
    return GetFileAttributesW(marker.c_str()) != INVALID_FILE_ATTRIBUTES;
}

bool FileExistsNonEmpty(const std::wstring& path)
{
    WIN32_FILE_ATTRIBUTE_DATA data = {};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        return false;
    }
    if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        return false;
    }
    const unsigned long long size =
        (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
    return size > 512ULL * 1024ULL;
}

void PostUpdateNotice(HWND hwnd, UpdateNotice* notice)
{
    if (notice == nullptr) {
        return;
    }
    if (IsWindow(hwnd) &&
        PostMessageW(hwnd, EG_UPDATE_RESULT_MESSAGE, 0, reinterpret_cast<LPARAM>(notice)) != FALSE) {
        return;  // payload 由 UI 线程释放
    }
    delete notice;
}

void InstallDownloadedUpdate(HWND hwnd);

long long NowTicks()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

bool BuildAutoStartCommand(wchar_t* out, int capacity)
{
    wchar_t modulePath[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    // 稳定的安装路径 + --autostart 标记，便于区分开机自启与手动运行。
    const int written = swprintf(out, static_cast<size_t>(capacity),
                                 L"\"%ls\" --autostart", modulePath);
    return written > 0;
}

bool IsAutoStartEnabled()
{
    wchar_t expected[MAX_PATH + 32] = {};
    if (!BuildAutoStartCommand(expected, MAX_PATH + 32)) {
        return false;
    }

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t value[2048] = {};
    DWORD size = sizeof(value);
    const LONG result = RegQueryValueExW(key, kRunValue, nullptr, nullptr,
                                         reinterpret_cast<BYTE*>(value), &size);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        return false;
    }
    // 仅在 Run 值确实指向当前可执行文件时才视为已启用，避免旧路径残留误报。
    return _wcsicmp(expected, value) == 0;
}

void SetAutoStartEnabled(bool enable)
{
    if (!enable) {
        HKEY key = nullptr;
        const LONG opened = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr,
                                            REG_OPTION_NON_VOLATILE, KEY_SET_VALUE,
                                            nullptr, &key, nullptr);
        if (opened != ERROR_SUCCESS) {
            LOG_ERROR(L"AutoStart: RegCreateKeyExW failed (%ld)", opened);
            return;
        }
        const LONG result = RegDeleteValueW(key, kRunValue);
        if (result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND) {
            LOG_INFO(L"AutoStart disabled");
        } else {
            LOG_ERROR(L"AutoStart: RegDeleteValueW failed (%ld)", result);
        }
        RegCloseKey(key);
        return;
    }

    wchar_t command[MAX_PATH + 32] = {};
    if (!BuildAutoStartCommand(command, MAX_PATH + 32)) {
        LOG_ERROR(L"AutoStart: could not build startup command");
        return;
    }

    HKEY key = nullptr;
    const LONG opened = RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr,
                                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE,
                                        nullptr, &key, nullptr);
    if (opened != ERROR_SUCCESS) {
        LOG_ERROR(L"AutoStart: RegCreateKeyExW failed (%ld)", opened);
        return;
    }
    const DWORD bytes = static_cast<DWORD>((wcslen(command) + 1) * sizeof(wchar_t));
    const LONG result = RegSetValueExW(key, kRunValue, 0, REG_SZ,
                                       reinterpret_cast<const BYTE*>(command), bytes);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        LOG_ERROR(L"AutoStart: RegSetValueExW failed (%ld)", result);
    } else {
        LOG_INFO(L"AutoStart enabled: %ls", command);
    }
}

void RefreshTooltip()
{
    if (!g_iconAdded) {
        return;
    }
    NOTIFYICONDATAW tip = g_nid;
    tip.uFlags = NIF_TIP;
    (void)swprintf(tip.szTip, 128, L"%ls", g_statusText);
    (void)Shell_NotifyIconW(NIM_MODIFY, &tip);
}

bool WriteUtf8File(const wchar_t* path, const std::wstring& text)
{
    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        Log_Win32Error(LOG_LEVEL_WARN, L"Diagnostics: CreateFileW", GetLastError());
        return false;
    }

    const int bytes = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1,
                                          nullptr, 0, nullptr, nullptr);
    bool ok = false;
    if (bytes > 1) {
        std::string utf8(static_cast<size_t>(bytes), '\0');
        (void)WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1,
                                  &utf8[0], bytes, nullptr, nullptr);
        DWORD written = 0;
        ok = WriteFile(file, utf8.data(), static_cast<DWORD>(bytes - 1), &written, nullptr) != FALSE;
    }
    CloseHandle(file);
    return ok;
}

void ExportDiagnostics(HWND hwnd, SharedState* state)
{
    const wchar_t* baseDir = Log_GetBaseDirectory();
    if (baseDir == nullptr || baseDir[0] == L'\0') {
        LOG_ERROR(L"Diagnostics export failed: base directory unavailable");
        return;
    }

    SYSTEMTIME now = {};
    GetLocalTime(&now);
    wchar_t destDir[MAX_PATH] = {};
    (void)swprintf(destDir, MAX_PATH,
                   L"%ls\\diagnostics\\EdgeGlow_diag_%04u%02u%02u_%02u%02u%02u",
                   baseDir, now.wYear, now.wMonth, now.wDay,
                   now.wHour, now.wMinute, now.wSecond);
    if (!Log_EnsureDirectory(destDir)) {
        LOG_ERROR(L"Diagnostics export failed: cannot create %ls", destDir);
        return;
    }

    const wchar_t* currentLog = Log_GetCurrentFilePath();
    if (currentLog != nullptr && currentLog[0] != L'\0') {
        wchar_t logDest[MAX_PATH] = {};
        (void)swprintf(logDest, MAX_PATH, L"%ls\\edgeglow.log", destDir);
        if (!CopyFileW(currentLog, logDest, FALSE)) {
            Log_Win32Error(LOG_LEVEL_WARN, L"Diagnostics: copy log file", GetLastError());
        }
    }

    const wchar_t* iniPath = Config_GetIniPath();
    if (iniPath != nullptr && iniPath[0] != L'\0' &&
        GetFileAttributesW(iniPath) != INVALID_FILE_ATTRIBUTES) {
        wchar_t iniDest[MAX_PATH] = {};
        (void)swprintf(iniDest, MAX_PATH, L"%ls\\edgeglow.ini", destDir);
        if (!CopyFileW(iniPath, iniDest, FALSE)) {
            Log_Win32Error(LOG_LEVEL_WARN, L"Diagnostics: copy ini file", GetLastError());
        }
    }

    wchar_t summaryPath[MAX_PATH] = {};
    (void)swprintf(summaryPath, MAX_PATH, L"%ls\\summary.txt", destDir);
    const std::wstring summary = BuildDiagnosticsText(state);
    (void)WriteUtf8File(summaryPath, summary);

    LOG_INFO(L"Diagnostics exported to %ls", destDir);

    const HINSTANCE result = ShellExecuteW(hwnd, L"open", destDir, nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        LOG_WARN(L"Diagnostics: ShellExecuteW failed to open %ls", destDir);
    }
}

void OpenLogDirectory(HWND hwnd)
{
    const wchar_t* logDir = Log_GetDirectory();
    if (logDir == nullptr || logDir[0] == L'\0') {
        LOG_WARN(L"Open log directory failed: directory unavailable");
        return;
    }
    (void)Log_EnsureDirectory(logDir);
    const HINSTANCE result = ShellExecuteW(hwnd, L"open", logDir, nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        LOG_WARN(L"Open log directory failed: ShellExecuteW error");
    }
}

void OpenDonationQRCode(HWND hwnd)
{
    (void)hwnd;
    DonationWindow_Show();
}

void OpenGitHubRepository(HWND hwnd)
{
    const HINSTANCE result = ShellExecuteW(
        hwnd, L"open", L"https://github.com/Lee-shihao/EdgeGlow",
        nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        LOG_WARN(L"Open GitHub repository failed: ShellExecuteW error");
    }
}

void OpenBugReport(HWND hwnd)
{
    const HINSTANCE result = ShellExecuteW(
        hwnd, L"open",
        L"https://github.com/Lee-shihao/EdgeGlow/issues/new/choose",
        nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        LOG_WARN(L"Open bug report failed: ShellExecuteW error");
    }
}

void ShowBalloon(HWND hwnd, const wchar_t* title, const wchar_t* text)
{
    if (!g_iconAdded || !IsWindow(hwnd)) {
        return;
    }
    NOTIFYICONDATAW tip = g_nid;
    tip.uFlags = NIF_INFO;
    tip.dwInfoFlags = NIIF_INFO;
    tip.uTimeout = 10000;
    (void)swprintf(tip.szInfoTitle, sizeof(tip.szInfoTitle) / sizeof(tip.szInfoTitle[0]),
                   L"%ls", title);
    (void)swprintf(tip.szInfo, sizeof(tip.szInfo) / sizeof(tip.szInfo[0]),
                   L"%ls", text);
    (void)Shell_NotifyIconW(NIM_MODIFY, &tip);
}

unsigned __stdcall UpdateCheckThread(void* parameter)
{
    HWND hwnd = static_cast<HWND>(parameter);
    HANDLE handles[2] = {g_updateStopEvent, g_updateManualEvent};
    ULONGLONG nextCheckTick = GetTickCount64() + kUpdateFirstDelayMs;

    for (;;) {
        const bool autoEnabled = g_autoCheckUpdate.load();
        DWORD waitMs = INFINITE;
        if (autoEnabled) {
            const ULONGLONG now = GetTickCount64();
            waitMs = now >= nextCheckTick ? 0 : static_cast<DWORD>(nextCheckTick - now);
        }
        const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, waitMs);
        if (wait != WAIT_TIMEOUT && wait != WAIT_OBJECT_0 + 1) {
            break;
        }
        const bool manual = (wait == WAIT_OBJECT_0 + 1);
        if (manual) {
            (void)ResetEvent(g_updateManualEvent);
        }
        if (!manual && !autoEnabled) {
            continue;
        }

        std::string version;
        const bool ok = UpdateCheck::FetchLatestVersion(&version);
        nextCheckTick = GetTickCount64() + kUpdateIntervalMs;

        if (!ok) {
            if (manual) {
                UpdateNotice* notice = new UpdateNotice();
                notice->kind = UpdateNotice::Kind::UpToDate;
                notice->manual = true;
                notice->error = L"check failed";
                PostUpdateNotice(hwnd, notice);
            }
            continue;
        }

        const int local[4] = {EDGEGLOW_VERSION_MAJOR, EDGEGLOW_VERSION_MINOR,
                              EDGEGLOW_VERSION_PATCH, EDGEGLOW_VERSION_BUILD};
        int remote[4] = {};
        const bool newer = UpdateCheck::ParseVersion(version.c_str(), remote) &&
                           UpdateCheck::IsNewer(remote, local);
        if (!newer) {
            UpdateNotice* notice = new UpdateNotice();
            notice->kind = UpdateNotice::Kind::UpToDate;
            notice->manual = manual;
            PostUpdateNotice(hwnd, notice);
            continue;
        }

        // 发现新版本：先通知界面（提示“正在后台下载”），再在本线程完成下载。
        {
            UpdateNotice* notice = new UpdateNotice();
            notice->kind = UpdateNotice::Kind::Available;
            notice->manual = manual;
            notice->version = version;
            PostUpdateNotice(hwnd, notice);
        }

        const bool portable = IsPortableInstall();
        const std::wstring expectedPath = UpdateCheck::UpdatesDirectory() + L"\\" +
            UpdateCheck::LocalInstallerFileName(version, portable);
        std::wstring downloadedPath;
        std::wstring error;
        bool downloaded = false;
        if (FileExistsNonEmpty(expectedPath)) {
            downloadedPath = expectedPath;
            downloaded = true;
        } else {
            downloaded = UpdateCheck::DownloadInstaller(version, portable, &downloadedPath, &error);
        }
        if (downloaded) {
            UpdateCheck::CleanupOldDownloads(version);
            UpdateNotice* notice = new UpdateNotice();
            notice->kind = UpdateNotice::Kind::Downloaded;
            notice->manual = manual;
            notice->version = version;
            notice->path = downloadedPath;
            PostUpdateNotice(hwnd, notice);
        } else {
            UpdateNotice* notice = new UpdateNotice();
            notice->kind = UpdateNotice::Kind::Failed;
            notice->manual = manual;
            notice->version = version;
            notice->error = error;
            PostUpdateNotice(hwnd, notice);
        }
    }
    return 0;
}

// 安装已下载的更新并退出当前实例（由托盘菜单 / 通知点击触发）。
void InstallDownloadedUpdate(HWND hwnd)
{
    if (g_updateState != UpdateState::Ready || g_updateInstallerPath.empty()) {
        return;
    }
    if (!FileExistsNonEmpty(g_updateInstallerPath)) {
        g_updateState = UpdateState::Failed;
        LOG_WARN(L"Update installer missing: %ls", g_updateInstallerPath.c_str());
        ShowBalloon(hwnd,
                    EdgeGlow_Text(L"EdgeGlow 更新", L"EdgeGlow update"),
                    EdgeGlow_Text(L"更新安装包丢失，请重新下载", L"Update installer is missing; please retry"));
        return;
    }
    const std::wstring dir = CurrentExeDirectory();
    const bool portable = IsPortableInstall();
    BOOL launched = FALSE;
    if (portable) {
        // 便携版：下载的 Portable 包会自行停止旧进程、解压到便携目录并启动新版本。
        launched = reinterpret_cast<INT_PTR>(ShellExecuteW(
                       hwnd, L"open", g_updateInstallerPath.c_str(), nullptr,
                       dir.c_str(), SW_SHOWNORMAL)) > 32;
    } else {
        // 标准版：静默安装到当前目录，保留现有快捷方式与自启状态，安装后自动启动。
        std::wstring args = L"/S --no-desktop --run";
        if (!IsAutoStartEnabled()) {
            args += L" --no-autostart";
        }
        if (!dir.empty()) {
            wchar_t dirArg[MAX_PATH + 16] = {};
            (void)swprintf(dirArg, MAX_PATH + 16, L" --dir=\"%ls\"", dir.c_str());
            args += dirArg;
        }
        launched = reinterpret_cast<INT_PTR>(ShellExecuteW(
                       hwnd, L"open", g_updateInstallerPath.c_str(), args.c_str(),
                       nullptr, SW_SHOWNORMAL)) > 32;
    }
    if (!launched) {
        LOG_WARN(L"Update install launch failed");
        ShowBalloon(hwnd,
                    EdgeGlow_Text(L"EdgeGlow 更新", L"EdgeGlow update"),
                    EdgeGlow_Text(L"无法启动安装程序，请手动运行已下载的安装包",
                                  L"Could not start the installer; run the downloaded setup manually"));
        UpdateCheck::OpenReleasePage(hwnd);
        return;
    }
    LOG_INFO(L"Update install launched (%ls): %ls", portable ? L"portable" : L"setup",
             g_updateInstallerPath.c_str());
    // 让安装程序可以替换正在运行的程序文件：正常退出当前实例。
    (void)PostMessageW(hwnd, WM_CLOSE, 0, 0);
}

void CycleLogLevel()
{
    const int next = ((int)Log_GetLevel() + 1) % 5;
    Log_SetLevel(static_cast<LogLevel>(next));
    PresenceDump_SetLevel(next);
    (void)Config_SaveLogLevel(next);
    LOG_INFO(L"Log level changed to %ls", Log_GetLevelName());
}

void ApplyResumeState(SharedState* state)
{
    if (state == nullptr) {
        return;
    }
    if (g_userPaused.load()) {
        state->current_state.store(AppState::PAUSED_MANUAL);
    } else {
        state->current_state.store(AppState::NORMAL_WORK);
    }
}

// 同步清零共享展示状态并请求 worker 重置 FSM；避免解锁/唤醒在 worker 处理前
// 用旧的 reminder_active 触发一次光晕。
void RequestFatigueReset(HWND hwnd, SharedState* state)
{
    if (state == nullptr) {
        return;
    }
    state->reset_request.store(true);
    state->fatigue_score.store(0.0f);
    state->reminder_active.store(false);
    state->posture_reminder_until_ms.store(0);
    if (hwnd != nullptr) {
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
    }
}

TrayMenuBadgeLevel BadgeLevelFor(RuntimeStatus runtime)
{
    switch (runtime) {
    case RuntimeStatus::RUNNING: return TrayMenuBadgeLevel::Ok;
    case RuntimeStatus::STARTING: return TrayMenuBadgeLevel::Warn;
    case RuntimeStatus::STOPPED: return TrayMenuBadgeLevel::Muted;
    default: return TrayMenuBadgeLevel::Error;
    }
}

void BuildTrayMenuModel(TrayMenuModel& model)
{
    const int percent = static_cast<int>(g_lastScore > 0.0f ? g_lastScore : 0.0f);
    const bool paused = Tray_IsUserPaused();

    wchar_t menuTitle[64] = {};
    (void)swprintf(menuTitle, 64, L"EdgeGlow v%ls", EDGEGLOW_VERSION_TEXT);
    model.title = menuTitle;
    wchar_t subtitle[96] = {};
    if (paused) {
        (void)swprintf(subtitle, 96,
                       EdgeGlow_Text(L"已暂停 · 工作负荷 %d",
                                     L"Paused · Load %d"), percent);
    } else {
        (void)swprintf(subtitle, 96,
                       EdgeGlow_Text(L"工作负荷 %d · %ls",
                                     L"Load %d · %ls"), percent,
                       g_lastPosture.c_str());
    }
    model.subtitle = subtitle;
    if (g_lastMock) {
        model.badge = L"MOCK";
        model.badgeLevel = TrayMenuBadgeLevel::Warn;
    } else {
        model.badge = RuntimeStatusText(g_lastRuntime);
        model.badgeLevel = BadgeLevelFor(g_lastRuntime);
    }

    auto addCommand = [&model](UINT command, const wchar_t* label,
                               const wchar_t* detail, bool checked, bool enabled = true) {
        TrayMenuItem item;
        item.kind = TrayMenuItem::Kind::Command;
        item.command = command;
        item.label = label;
        if (detail != nullptr) {
            item.detail = detail;
        }
        item.checked = checked;
        item.enabled = enabled;
        model.items.push_back(item);
    };
    auto addSeparator = [&model]() {
        TrayMenuItem item;
        item.kind = TrayMenuItem::Kind::Separator;
        model.items.push_back(item);
    };

    addCommand(EG_CMD_OPEN_PANEL,
               EdgeGlow_Text(L"打开状态面板", L"Open status panel"), L"", false);
    addSeparator();

    if (paused) {
        const long long remaining =
            g_pauseUntilTicks.load() > NowTicks()
                ? g_pauseUntilTicks.load() - NowTicks()
                : 0LL;
        wchar_t detail[32] = {};
        (void)swprintf(detail, 32,
                       EdgeGlow_Text(L"剩余 %02lld:%02lld",
                                     L"%02lld:%02lld left"),
                       remaining / 60, remaining % 60);
        addCommand(EG_CMD_RESUME,
                   EdgeGlow_Text(L"恢复提醒", L"Resume reminders"),
                   detail, false);
    } else {
        addCommand(EG_CMD_PAUSE_30,
                   EdgeGlow_Text(L"暂停提醒", L"Pause reminders"),
                   EdgeGlow_Text(L"30 分钟", L"30 minutes"), false);
    }

    addSeparator();
    addCommand(EG_CMD_CALIBRATE,
               EdgeGlow_Text(L"校准标准坐姿", L"Calibrate posture"), L"", false);
    addCommand(EG_CMD_RESET,
               EdgeGlow_Text(L"重置当前负荷", L"Reset work load"), L"", false);
    addSeparator();
    addCommand(EG_CMD_AUTOSTART,
               EdgeGlow_Text(L"开机自动启动", L"Start at login"), L"",
               IsAutoStartEnabled());
    addCommand(EG_CMD_AUTO_UPDATE,
               EdgeGlow_Text(L"自动检查更新", L"Auto-check updates"),
               EdgeGlow_Text(L"每 24 小时", L"Every 24 hours"),
               g_autoCheckUpdate.load());
    if (g_updateState == UpdateState::Downloading) {
        wchar_t detail[64] = {};
        (void)swprintf(detail, 64, L"v%ls", g_latestVersion.c_str());
        addCommand(EG_CMD_CHECK_UPDATE,
                   EdgeGlow_Text(L"正在下载更新…", L"Downloading update..."),
                   detail, false, false);
    } else if (g_updateState == UpdateState::Ready) {
        wchar_t label[96] = {};
        (void)swprintf(label, 96,
                       EdgeGlow_Text(L"安装更新 v%ls 并重启", L"Install v%ls and restart"),
                       g_downloadedVersion.c_str());
        addCommand(EG_CMD_INSTALL_UPDATE, label,
                   EdgeGlow_Text(L"已下载", L"Ready"), false);
        addCommand(EG_CMD_OPEN_RELEASE,
                   EdgeGlow_Text(L"打开发布页面", L"Open release page"), L"", false);
    } else if (g_updateState == UpdateState::Failed) {
        wchar_t detail[64] = {};
        (void)swprintf(detail, 64, L"v%ls", g_latestVersion.c_str());
        addCommand(EG_CMD_DOWNLOAD_UPDATE,
                   EdgeGlow_Text(L"重试下载更新", L"Retry update download"),
                   detail, false);
        addCommand(EG_CMD_OPEN_RELEASE,
                   EdgeGlow_Text(L"打开下载页面", L"Open download page"), L"", false);
    } else {
        addCommand(EG_CMD_CHECK_UPDATE,
                   EdgeGlow_Text(L"检查更新", L"Check for updates"), L"", false);
    }
    addSeparator();
    addCommand(EG_CMD_DONATE,
               EdgeGlow_Text(L"支持捐赠", L"Support"), L"WeChat QR", false);
    addCommand(EG_CMD_GITHUB_STAR,
               EdgeGlow_Text(L"关注项目", L"Star on GitHub"), L"GitHub", false);
    addSeparator();
    addCommand(EG_CMD_EXIT, EdgeGlow_Text(L"退出", L"Exit"), L"", false);
}

void ShowTrayMenu(HWND hwnd)
{
    POINT point = {};
    if (!GetCursorPos(&point)) {
        return;
    }

    TrayMenuModel model;
    BuildTrayMenuModel(model);
    const UINT command = TrayMenu_Popup(hwnd, model, point);
    if (command != 0) {
        Tray_OnCommand(hwnd, MAKEWPARAM(command, 0), g_state);
    }
}

} // namespace

bool Tray_ClearAutoStartCommand()
{
    HKEY key = nullptr;
    const LONG opened = RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_SET_VALUE, &key);
    if (opened != ERROR_SUCCESS) {
        return opened == ERROR_FILE_NOT_FOUND;
    }
    const LONG result = RegDeleteValueW(key, kRunValue);
    RegCloseKey(key);
    return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND;
}

void Tray_Init(HWND hwnd, HINSTANCE hInst, SharedState* state)
{
    g_state = state;
    g_iconAdded = false;

    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = kTrayIconId;
    g_nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = EG_TRAY_MESSAGE;
    // 托盘图标按系统小图标尺寸加载（随 DPI 缩放），避免 32x32 图标被外壳压缩后发虚。
    int smallCx = GetSystemMetrics(SM_CXSMICON);
    int smallCy = GetSystemMetrics(SM_CYSMICON);
    if (smallCx <= 0) {
        smallCx = 16;
    }
    if (smallCy <= 0) {
        smallCy = 16;
    }
    g_trayIcon = reinterpret_cast<HICON>(
        LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON), IMAGE_ICON,
                   smallCx, smallCy, LR_DEFAULTCOLOR));
    g_trayIconOwned = (g_trayIcon != nullptr);
    if (g_trayIcon == nullptr) {
        g_trayIcon = LoadIconW(hInst, MAKEINTRESOURCEW(IDI_APP_ICON));
    }
    g_nid.hIcon = g_trayIcon;
    (void)swprintf(g_nid.szTip, 128, L"%ls", g_statusText);

    SetLastError(0);
    g_iconAdded = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    if (!g_iconAdded) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Tray Shell_NotifyIconW(NIM_ADD)", GetLastError());
    }

    if (!WTSRegisterSessionNotification(hwnd, NOTIFY_FOR_THIS_SESSION)) {
        Log_Win32Error(LOG_LEVEL_WARN, L"Tray WTSRegisterSessionNotification", GetLastError());
    }
    g_autoCheckUpdate.store(Config_Get()->auto_check_update);
    g_updateStopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_updateManualEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (g_updateStopEvent != nullptr && g_updateManualEvent != nullptr) {
        unsigned threadId = 0;
        g_updateThread = reinterpret_cast<HANDLE>(
            _beginthreadex(nullptr, 0, UpdateCheckThread, hwnd, 0, &threadId));
    }
    LOG_DEBUG(L"Tray initialized (icon=%d)", g_iconAdded ? 1 : 0);
}

void Tray_Shutdown(HWND hwnd)
{
    if (g_updateStopEvent != nullptr) {
        (void)SetEvent(g_updateStopEvent);
    }
    if (g_updateThread != nullptr) {
        (void)WaitForSingleObject(g_updateThread, 2000);
        (void)CloseHandle(g_updateThread);
        g_updateThread = nullptr;
    }
    // 事件句柄留待进程退出释放，避免后台线程仍在使用时句柄悬空。
    TrayMenu_Shutdown();
    (void)WTSUnRegisterSessionNotification(hwnd);
    if (g_iconAdded) {
        (void)Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_iconAdded = false;
    }
    if (g_trayIcon != nullptr) {
        if (g_trayIconOwned) {
            (void)DestroyIcon(g_trayIcon);
        }
        g_trayIcon = nullptr;
        g_trayIconOwned = false;
    }
    g_state = nullptr;
    LOG_INFO(L"Tray shutdown");
}

void Tray_OnTrayIconMessage(HWND hwnd, LPARAM lParam)
{
    if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
        ShowTrayMenu(hwnd);
    } else if (lParam == WM_LBUTTONDBLCLK) {
        (void)PostMessageW(hwnd, EG_SHOW_PANEL_MESSAGE, 0, 0);
    } else if (lParam == NIN_BALLOONUSERCLICK && g_updateState == UpdateState::Ready) {
        InstallDownloadedUpdate(hwnd);
    }
}

void Tray_OnCommand(HWND hwnd, WPARAM wParam, SharedState* state)
{
    const UINT command = LOWORD(wParam);
    switch (command) {
    case EG_CMD_CALIBRATE:
        LOG_INFO(L"User command: calibrate standard sitting pose");
        state->calib_status.store(1);
        (void)SetTimer(hwnd, kTimerCalibrateDelay, 2000, nullptr);
        break;
    case EG_CMD_TEST_GLOW:
        LOG_INFO(L"User command: test edge glow (8s)");
        state->test_glow_started_ms.store(GetTickCount64());
        state->test_glow_active.store(true);
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        (void)SetTimer(hwnd, kTimerTestGlow, EG_GLOW_PREVIEW_MS, nullptr);
        LOG_INFO(L"Test glow requested: flag set, refresh message posted");
        break;
    case EG_CMD_TEST_SOLID:
        LOG_INFO(L"User command: test solid red border (3s)");
        state->test_solid_active.store(true);
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        (void)SetTimer(hwnd, kTimerTestSolid, 3000, nullptr);
        break;
    case EG_CMD_RESET:
        LOG_INFO(L"User command: reset fatigue score");
        RequestFatigueReset(hwnd, state);
        break;
    case EG_CMD_PAUSE_30:
    case EG_CMD_PAUSE_60: {
        const long long seconds = (command == EG_CMD_PAUSE_30) ? kPause30Sec : kPause60Sec;
        g_pauseUntilTicks.store(NowTicks() + seconds);
        g_userPaused.store(true);
        state->current_state.store(AppState::PAUSED_MANUAL);
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        LOG_INFO(L"User paused reminders for %lld minutes", seconds / 60);
        break;
    }
    case EG_CMD_RESUME:
        g_pauseUntilTicks.store(0);
        g_userPaused.store(false);
        if (!g_systemSuspended.load()) {
            state->current_state.store(AppState::NORMAL_WORK);
        }
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        LOG_INFO(L"User resumed reminders");
        break;
    case EG_CMD_AUTOSTART:
        SetAutoStartEnabled(!IsAutoStartEnabled());
        break;
    case EG_CMD_AUTO_UPDATE: {
        const bool next = !g_autoCheckUpdate.load();
        if (Config_SaveAutoCheckUpdate(next)) {
            g_autoCheckUpdate.store(next);
        }
        LOG_INFO(L"Auto-check updates %ls",
                 g_autoCheckUpdate.load() ? L"enabled" : L"disabled");
        break;
    }
    case EG_CMD_CHECK_UPDATE:
    case EG_CMD_DOWNLOAD_UPDATE:
        if (g_updateState != UpdateState::Downloading && g_updateManualEvent != nullptr) {
            (void)SetEvent(g_updateManualEvent);
        }
        break;
    case EG_CMD_INSTALL_UPDATE:
        InstallDownloadedUpdate(hwnd);
        break;
    case EG_CMD_OPEN_RELEASE:
        UpdateCheck::OpenReleasePage(hwnd);
        break;
    case EG_CMD_OPEN_PANEL:
        (void)PostMessageW(hwnd, EG_SHOW_PANEL_MESSAGE, 0, 0);
        break;
    case EG_CMD_SHOW_PREVIEW:
        (void)PostMessageW(hwnd, EG_SHOW_PREVIEW_MESSAGE, 0, 0);
        break;
    case EG_CMD_OPEN_LOG_DIR:
        OpenLogDirectory(hwnd);
        break;
    case EG_CMD_EXPORT_DIAG:
        ExportDiagnostics(hwnd, state);
        break;
    case EG_CMD_CYCLE_LOG_LEVEL:
        CycleLogLevel();
        break;
    case EG_CMD_DONATE:
        LOG_INFO(L"User command: open donation QR");
        OpenDonationQRCode(hwnd);
        break;
    case EG_CMD_GITHUB_STAR:
        LOG_INFO(L"User command: open GitHub repository");
        OpenGitHubRepository(hwnd);
        break;
    case EG_CMD_REPORT_BUG:
        LOG_INFO(L"User command: open bug report");
        OpenBugReport(hwnd);
        break;
    case EG_CMD_EXIT:
        LOG_INFO(L"User command: exit");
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
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        LOG_INFO(L"Test glow ended (8s elapsed)");
    } else if (wParam == kTimerTestSolid) {
        (void)KillTimer(hwnd, kTimerTestSolid);
        state->test_solid_active.store(false);
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        LOG_INFO(L"Test solid red border ended (3s elapsed)");
    } else if (wParam == kTimerCalibrateDelay) {
        (void)KillTimer(hwnd, kTimerCalibrateDelay);
        state->calibrate_request.store(true);
        LOG_INFO(L"Calibration capture requested");
    }
}

void Tray_OnSessionChange(HWND hwnd, WPARAM wParam, SharedState* state)
{
    switch (LOWORD(wParam)) {
    case WTS_SESSION_LOCK:
        g_suspendTicks.store(NowTicks());
        g_systemSuspended.store(true);
        state->current_state.store(AppState::PAUSED_SYSTEM);
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        LOG_INFO(L"Session locked: timers suspended");
        break;
    case WTS_SESSION_UNLOCK: {
        const long long elapsed = NowTicks() - g_suspendTicks.load();
        LOG_INFO(L"Session unlocked after %lld seconds", elapsed);
        bool resetRequested = false;
        if (g_systemSuspended.load() &&
            elapsed >= static_cast<long long>(Config_Get()->rest_duration_min) * 60LL) {
            resetRequested = true;
            LOG_INFO(L"Lock duration reached built-in rest duration: fatigue reset requested");
        }
        g_systemSuspended.store(false);
        ApplyResumeState(state);
        if (resetRequested) {
            RequestFatigueReset(hwnd, state);
        } else {
            (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        }
        break;
    }
    default:
        break;
    }
}

bool Tray_OnPowerBroadcast(HWND hwnd, WPARAM wParam, SharedState* state)
{
    switch (wParam) {
    case PBT_APMSUSPEND:
        g_suspendTicks.store(NowTicks());
        g_systemSuspended.store(true);
        state->current_state.store(AppState::PAUSED_SYSTEM);
        (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        LOG_INFO(L"System suspend: timers frozen");
        return TRUE;
    case PBT_APMRESUMEAUTOMATIC: {
        const long long elapsed = NowTicks() - g_suspendTicks.load();
        LOG_INFO(L"System resumed after %lld seconds", elapsed);
        bool resetRequested = false;
        if (g_systemSuspended.load() &&
            elapsed >= static_cast<long long>(Config_Get()->rest_duration_min) * 60LL) {
            resetRequested = true;
            LOG_INFO(L"Suspend duration reached built-in rest duration: fatigue reset requested");
        }
        g_systemSuspended.store(false);
        ApplyResumeState(state);
        if (resetRequested) {
            RequestFatigueReset(hwnd, state);
        } else {
            (void)PostMessageW(hwnd, EG_OVERLAY_REFRESH_MESSAGE, 0, 0);
        }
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
        if (g_state != nullptr && !g_systemSuspended.load()) {
            g_state->current_state.store(AppState::NORMAL_WORK);
        }
        return false;
    }
    return true;
}

bool Tray_IsSystemSuspended()
{
    return g_systemSuspended.load();
}

void Tray_UpdateStatusText(float score, const wchar_t* posture,
                           RuntimeStatus runtime, bool mock_mode)
{
    g_lastScore = score;
    g_lastPosture = posture != nullptr
                        ? posture
                        : EdgeGlow_Text(L"未知", L"Unknown");
    g_lastRuntime = runtime;
    g_lastMock = mock_mode;
    const int percent = static_cast<int>(score > 0.0f ? score : 0.0f);
    (void)swprintf(g_statusText, 128,
                   EdgeGlow_Text(L"EdgeGlow | 工作负荷: %d | 状态: %ls | %ls%ls",
                                 L"EdgeGlow | Load: %d | State: %ls | %ls%ls"),
                   percent, posture != nullptr ? posture : EdgeGlow_Text(L"未知", L"Unknown"),
                   RuntimeStatusText(runtime), mock_mode ? L" | MOCK" : L"");
    RefreshTooltip();
}

void Tray_OnUpdateResult(HWND hwnd, WPARAM wParam, LPARAM lParam, SharedState* state)
{
    (void)wParam;
    (void)state;
    UpdateNotice* notice = reinterpret_cast<UpdateNotice*>(lParam);
    if (notice == nullptr) {
        return;
    }
    const UpdateNotice::Kind kind = notice->kind;
    const bool manual = notice->manual;
    const std::string versionText = notice->version;
    const std::wstring path = notice->path;
    const std::wstring error = notice->error;
    delete notice;

    if (kind == UpdateNotice::Kind::UpToDate) {
        if (!error.empty()) {
            LOG_INFO(L"Update check: request failed");
            if (manual) {
                ShowBalloon(hwnd,
                            EdgeGlow_Text(L"EdgeGlow 更新", L"EdgeGlow update"),
                            EdgeGlow_Text(L"暂时无法连接 GitHub，请稍后再试",
                                          L"Could not reach GitHub; try again later"));
            }
            return;
        }
        g_updateState = UpdateState::Idle;
        g_latestVersion.clear();
        g_downloadedVersion.clear();
        g_updateInstallerPath.clear();
        g_notifiedVersion.clear();
        LOG_INFO(L"Update check: up to date (version=%ls)", EDGEGLOW_VERSION_TEXT);
        if (manual) {
            ShowBalloon(hwnd,
                        EdgeGlow_Text(L"EdgeGlow 更新", L"EdgeGlow update"),
                        EdgeGlow_Text(L"已是最新版本", L"You are up to date"));
        }
        return;
    }

    const std::wstring wide = Utf8ToWide(versionText);
    if (kind == UpdateNotice::Kind::Available) {
        g_updateState = UpdateState::Downloading;
        g_latestVersion = wide;
        g_updateInstallerPath.clear();
        LOG_INFO(L"Update available: %ls (current %ls), downloading in background",
                 wide.c_str(), EDGEGLOW_VERSION_TEXT);
        if (g_notifiedVersion != wide) {
            g_notifiedVersion = wide;
            wchar_t message[192] = {};
            (void)swprintf(message, sizeof(message) / sizeof(message[0]),
                           EdgeGlow_Text(L"发现新版本 %ls，正在后台下载更新…",
                                         L"Version %ls available; downloading in background..."),
                           wide.c_str());
            ShowBalloon(hwnd,
                        EdgeGlow_Text(L"EdgeGlow 有新版本", L"EdgeGlow update available"),
                        message);
        }
        return;
    }
    if (kind == UpdateNotice::Kind::Downloaded) {
        g_updateState = UpdateState::Ready;
        g_latestVersion = wide;
        g_downloadedVersion = wide;
        g_updateInstallerPath = path;
        LOG_INFO(L"Update downloaded: %ls", path.c_str());
        wchar_t message[256] = {};
        (void)swprintf(message, sizeof(message) / sizeof(message[0]),
                       EdgeGlow_Text(L"新版本 %ls 已就绪，点击此通知立即安装并重启",
                                     L"Version %ls is ready; click this notification to install and restart"),
                       wide.c_str());
        ShowBalloon(hwnd,
                    EdgeGlow_Text(L"EdgeGlow 更新已就绪", L"EdgeGlow update ready"),
                    message);
        return;
    }
    // Failed
    g_updateState = UpdateState::Failed;
    g_latestVersion = wide;
    g_updateInstallerPath.clear();
    LOG_WARN(L"Update download failed: %ls", error.c_str());
    if (manual) {
        ShowBalloon(hwnd,
                    EdgeGlow_Text(L"EdgeGlow 更新", L"EdgeGlow update"),
                    EdgeGlow_Text(L"更新下载失败，请检查网络后重试",
                                  L"Update download failed; check your network and retry"));
    }
}
