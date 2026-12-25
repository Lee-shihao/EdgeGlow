// Native Win32 installer / uninstaller / portable launcher for EdgeGlow.
// One self-contained executable with the payload embedded as RCDATA.
//   - default name        -> install wizard
//   - name has "Uninstall" or --uninstall -> uninstall wizard
//   - name has "Portable" or --portable   -> extract & run, no installation

#include "setup_resource.h"
#include "version.h"
#include "../src/localization.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <objbase.h>
#include <gdiplus.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

using namespace Gdiplus;

#ifdef _MSC_VER
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdiplus.lib")
#endif

namespace {

const wchar_t* kAppName = L"EdgeGlow";
const wchar_t* kExeName = L"EdgeGlow.exe";
const wchar_t* kUninstallExe = L"Uninstall.exe";
const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
const wchar_t* kUninstallKey =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\EdgeGlow";
const wchar_t* kValueDisplayName = L"DisplayName";
const wchar_t* kValueDisplayVersion = L"DisplayVersion";
const wchar_t* kValuePublisher = L"Publisher";
const wchar_t* kValueDisplayIcon = L"DisplayIcon";
const wchar_t* kValueInstallLocation = L"InstallLocation";
const wchar_t* kValueUninstallString = L"UninstallString";
const wchar_t* kValueQuietUninstall = L"QuietUninstallString";
const wchar_t* kValueEstimatedSize = L"EstimatedSize";
const wchar_t* kValueNoModify = L"NoModify";
const wchar_t* kValueNoRepair = L"NoRepair";
const wchar_t* kValueDesktopShortcut = L"EdgeGlowDesktopShortcut";
const wchar_t* kValueAutoStart = L"EdgeGlowAutoStart";

const uint32_t kPayloadMagic = 0x4B504745; // "EGPK"
const uint32_t kPayloadVersion = 1;

const int kWindowW = 520;
const int kWindowH = 452;

const Color kBgTop(255, 21, 23, 28);
const Color kBgBottom(255, 14, 16, 20);
const Color kCard(255, 27, 30, 38);
const Color kCardBorder(255, 43, 47, 58);
const Color kCardHover(255, 36, 40, 50);
const Color kTextPrimary(255, 243, 244, 246);
const Color kTextSecondary(255, 156, 163, 175);
const Color kTextMuted(255, 107, 114, 128);
const Color kAccentA(255, 255, 94, 94);
const Color kAccentB(255, 235, 45, 45);
const Color kGreen(255, 61, 214, 140);
const Color kRed(255, 248, 113, 113);
const Color kInputBg(255, 18, 20, 25);

enum class Mode { Install, Uninstall, Portable };
enum class Phase { Ready, Busy, Done, Failed };

struct Options {
    Mode mode = Mode::Install;
    bool silent = false;
    bool desktopShortcut = true;
    bool autoStart = true;
    bool runAfterInstall = false;  // 静默更新安装完成后自动启动新版本
    std::wstring installDir;
};

struct PayloadEntry {
    std::wstring name;
    std::vector<uint8_t> data;
};

enum HitId {
    HitNone = -1,
    HitPath = 0,
    HitBrowse,
    HitDesktop,
    HitAutoStart,
    HitLaunch,
    HitAction,
    HitCancel
};

struct State {
    Options opt;
    HWND hwnd = nullptr;
    HICON icon = nullptr;
    FontFamily* family = nullptr;
    Font* titleFont = nullptr;
    Font* bodyFont = nullptr;
    Font* labelFont = nullptr;
    Font* smallFont = nullptr;
    Bitmap* backbuffer = nullptr;
    int backW = 0;
    int backH = 0;

    Phase phase = Phase::Ready;
    int progress = 0;
    std::wstring statusText;
    std::wstring pathText;
    bool desktopChecked = true;
    bool autoStartChecked = true;
    bool launchChecked = true;
    bool uninstallArmed = false;
    ULONGLONG armTick = 0;

    int hover = HitNone;
    int pressed = HitNone;
    bool pathFocused = false;
    bool done = false;

    RectF rects[8];
};

State g_state;

// ---------------- System helpers ----------------

std::wstring GetSelfPath()
{
    wchar_t buf[MAX_PATH] = {};
    const DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return std::wstring(buf, len < MAX_PATH ? len : 0);
}

std::wstring GetKnownFolder(REFKNOWNFOLDERID id)
{
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &path)) || path == nullptr) {
        return std::wstring();
    }
    std::wstring result(path);
    CoTaskMemFree(path);
    return result;
}

std::wstring DefaultInstallDir()
{
    const std::wstring local = GetKnownFolder(FOLDERID_LocalAppData);
    return local.empty() ? std::wstring() : local + L"\\Programs\\EdgeGlow";
}

std::wstring PortableDir()
{
    const std::wstring local = GetKnownFolder(FOLDERID_LocalAppData);
    return local.empty() ? std::wstring() : local + L"\\EdgeGlow\\Portable";
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name)
{
    std::wstring result = dir;
    while (!result.empty() && (result.back() == L'\\' || result.back() == L'/')) {
        result.pop_back();
    }
    result += L'\\';
    result += name;
    return result;
}

bool EnsureDir(const std::wstring& path)
{
    if (path.empty()) {
        return false;
    }
    std::wstring current;
    for (size_t i = 0; i < path.size(); ++i) {
        const wchar_t ch = path[i];
        current.push_back(ch);
        if ((ch == L'\\' || ch == L'/') && i > 2) {
            const std::wstring part = current.substr(0, current.size() - 1);
            if (!part.empty() && GetFileAttributesW(part.c_str()) == INVALID_FILE_ATTRIBUTES &&
                !CreateDirectoryW(part.c_str(), nullptr)) {
                return false;
            }
        }
    }
    const DWORD attr = GetFileAttributesW(path.c_str());
    if (attr != INVALID_FILE_ATTRIBUTES) {
        return (attr & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return CreateDirectoryW(path.c_str(), nullptr) != FALSE;
}

bool ValidateInstallPath(const std::wstring& path, std::wstring& error)
{
    if (path.size() < 3) {
        error = EdgeGlow_Text(L"安装路径不能为空或过短。",
                              L"Install path is empty or too short.");
        return false;
    }
    if (path.size() > MAX_PATH - 64) {
        error = EdgeGlow_Text(L"安装路径过长。", L"Install path is too long.");
        return false;
    }
    bool hasColon = false;
    for (size_t i = 0; i < path.size(); ++i) {
        const wchar_t ch = path[i];
        if (ch == L':') {
            if (i != 1 || hasColon) {
                error = EdgeGlow_Text(L"安装路径包含非法字符 ':'。",
                                      L"Install path contains an invalid ':' character.");
                return false;
            }
            hasColon = true;
        } else if (ch == L'<' || ch == L'>' || ch == L'"' || ch == L'|' ||
                   ch == L'?' || ch == L'*') {
            error = EdgeGlow_Text(L"安装路径包含非法字符。",
                                  L"Install path contains invalid characters.");
            return false;
        }
    }
    if (!hasColon) {
        error = EdgeGlow_Text(L"请输入完整路径（例如 C:\\...）。",
                              L"Enter a complete path (for example C:\\...).");
        return false;
    }
    return true;
}

// ---------------- Payload ----------------

bool ReadU32(const uint8_t* data, size_t size, size_t& offset, uint32_t& out)
{
    if (offset + 4 > size) {
        return false;
    }
    out = static_cast<uint32_t>(data[offset]) |
          (static_cast<uint32_t>(data[offset + 1]) << 8) |
          (static_cast<uint32_t>(data[offset + 2]) << 16) |
          (static_cast<uint32_t>(data[offset + 3]) << 24);
    offset += 4;
    return true;
}

bool ParsePayload(const uint8_t* data, size_t size, std::vector<PayloadEntry>& out)
{
    size_t offset = 0;
    uint32_t magic = 0, version = 0, count = 0;
    if (!ReadU32(data, size, offset, magic) || magic != kPayloadMagic ||
        !ReadU32(data, size, offset, version) || version != kPayloadVersion ||
        !ReadU32(data, size, offset, count) || count > 1024) {
        return false;
    }
    out.clear();
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t nameLen = 0, fileSize = 0;
        if (!ReadU32(data, size, offset, nameLen) || nameLen == 0 || nameLen > 1024 ||
            offset + nameLen > size) {
            return false;
        }
        const std::string utf8(reinterpret_cast<const char*>(data + offset), nameLen);
        offset += nameLen;
        const int wideLen = MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, nullptr, 0);
        if (wideLen <= 1) {
            return false;
        }
        std::wstring name(static_cast<size_t>(wideLen) - 1, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, utf8.c_str(), -1, &name[0], wideLen);
        if (name.find(L"..") != std::wstring::npos || name[0] == L'\\' || name[0] == L'/') {
            return false;
        }
        if (!ReadU32(data, size, offset, fileSize) || offset + fileSize > size) {
            return false;
        }
        PayloadEntry entry;
        entry.name = name;
        entry.data.assign(data + offset, data + offset + fileSize);
        offset += fileSize;
        out.push_back(std::move(entry));
    }
    return true;
}

bool GetEmbeddedPayloadView(const uint8_t*& data, size_t& size)
{
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(IDR_PAYLOAD), RT_RCDATA);
    if (resource == nullptr) {
        return false;
    }
    size = SizeofResource(module, resource);
    HGLOBAL handle = LoadResource(module, resource);
    if (size == 0 || handle == nullptr) {
        return false;
    }
    const void* ptr = LockResource(handle);
    if (ptr == nullptr) {
        return false;
    }
    data = static_cast<const uint8_t*>(ptr);
    return true;
}

bool LoadEmbeddedPayload(std::vector<PayloadEntry>& out)
{
    const uint8_t* data = nullptr;
    size_t size = 0;
    return GetEmbeddedPayloadView(data, size) && ParsePayload(data, size, out);
}

bool IsTransientFileError(DWORD error)
{
    return error == ERROR_SHARING_VIOLATION || error == ERROR_ACCESS_DENIED ||
           error == ERROR_LOCK_VIOLATION;
}

bool WriteFileAtomic(const std::wstring& path, const uint8_t* data, size_t size)
{
    const std::wstring tempPath = path + L".tmp";
    for (int attempt = 0; attempt < 30; ++attempt) {
        HANDLE file = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                  CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            const DWORD error = GetLastError();
            if (IsTransientFileError(error) && attempt < 29) {
                Sleep(100);
                continue;
            }
            return false;
        }
        size_t writtenTotal = 0;
        bool writeOk = true;
        while (writtenTotal < size) {
            DWORD written = 0;
            const DWORD chunk = static_cast<DWORD>(std::min<size_t>(size - writtenTotal, 1024 * 1024));
            if (!WriteFile(file, data + writtenTotal, chunk, &written, nullptr) || written == 0) {
                writeOk = false;
                break;
            }
            writtenTotal += written;
        }
        CloseHandle(file);
        if (!writeOk) {
            DeleteFileW(tempPath.c_str());
            return false;
        }
        if (MoveFileExW(tempPath.c_str(), path.c_str(),
                        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            return true;
        }
        const DWORD moveError = GetLastError();
        DeleteFileW(tempPath.c_str());
        if (!IsTransientFileError(moveError) || attempt >= 29) {
            return false;
        }
        Sleep(100);
    }
    return false;
}

std::string ReadMarkerText(const std::wstring& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return std::string();
    }
    char buffer[160] = {};
    DWORD read = 0;
    const BOOL ok = ReadFile(file, buffer, sizeof(buffer) - 1, &read, nullptr);
    CloseHandle(file);
    if (!ok) {
        return std::string();
    }
    std::string text(buffer, buffer + read);
    while (!text.empty() &&
           (text.back() == '\0' || text.back() == '\r' || text.back() == '\n')) {
        text.pop_back();
    }
    return text;
}

std::string BuildPortableMarker(const uint8_t* payload, size_t payloadSize)
{
    uint64_t hash = 1469598103934665603ULL;
    for (size_t i = 0; i < payloadSize; ++i) {
        hash ^= payload[i];
        hash *= 1099511628211ULL;
    }
    std::string marker;
    for (const wchar_t* p = EDGEGLOW_VERSION_TEXT; p != nullptr && *p != L'\0'; ++p) {
        marker.push_back(static_cast<char>(*p));
    }
    char suffix[48] = {};
    std::snprintf(suffix, sizeof(suffix), "|%016llX|%zu",
                  static_cast<unsigned long long>(hash), payloadSize);
    marker += suffix;
    return marker;
}

struct NamedMutex {
    HANDLE handle = nullptr;
    bool owned = false;

    NamedMutex(const wchar_t* name, DWORD timeoutMs)
    {
        handle = CreateMutexW(nullptr, FALSE, name);
        if (handle != nullptr) {
            const DWORD result = WaitForSingleObject(handle, timeoutMs);
            owned = (result == WAIT_OBJECT_0 || result == WAIT_ABANDONED);
        }
    }

    ~NamedMutex()
    {
        if (handle != nullptr) {
            if (owned) {
                ReleaseMutex(handle);
            }
            CloseHandle(handle);
        }
    }
};

bool ExtractPayload(const std::vector<PayloadEntry>& entries, const std::wstring& installDir,
                    size_t& outBytes, std::wstring& error)
{
    outBytes = 0;
    for (const auto& entry : entries) {
        const std::wstring dest = JoinPath(installDir, entry.name);
        const size_t slash = dest.find_last_of(L"\\/");
        if (slash != std::wstring::npos && !EnsureDir(dest.substr(0, slash))) {
            error = EdgeGlow_Text(L"无法创建目录：", L"Cannot create directory: ") + dest.substr(0, slash);
            return false;
        }
        if (!WriteFileAtomic(dest, entry.data.data(), entry.data.size())) {
            error = EdgeGlow_Text(L"无法写入文件：", L"Cannot write file: ") + entry.name;
            return false;
        }
        outBytes += entry.data.size();
    }
    return true;
}

// ---------------- Running process control ----------------

BOOL CALLBACK PostCloseToProcessWindows(HWND hwnd, LPARAM lParam)
{
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid == static_cast<DWORD>(lParam)) {
        (void)PostMessageW(hwnd, WM_CLOSE, 0, 0);
    }
    return TRUE;
}

void StopRunningApp(const std::wstring& targetExe)
{
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return;
    }
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            if (_wcsicmp(entry.szExeFile, kExeName) != 0) {
                continue;
            }
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE |
                                          SYNCHRONIZE,
                                      FALSE, entry.th32ProcessID);
            if (proc == nullptr) {
                continue;
            }
            wchar_t path[MAX_PATH] = {};
            DWORD len = MAX_PATH;
            const BOOL queried = QueryFullProcessImageNameW(proc, 0, path, &len);
            if (queried && _wcsicmp(std::wstring(path, len).c_str(), targetExe.c_str()) == 0) {
                // 先请求优雅退出（保存疲劳状态并清理资源），超时后再强制终止。
                EnumWindows(PostCloseToProcessWindows,
                            static_cast<LPARAM>(entry.th32ProcessID));
                if (WaitForSingleObject(proc, 8000) == WAIT_TIMEOUT) {
                    TerminateProcess(proc, 0);
                    WaitForSingleObject(proc, 3000);
                }
            }
            CloseHandle(proc);
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
}

// ---------------- Shortcuts ----------------

bool CreateShortcut(const std::wstring& linkPath, const std::wstring& targetExe,
                    const std::wstring& workingDir)
{
    IShellLinkW* link = nullptr;
    const HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                        IID_IShellLinkW, reinterpret_cast<void**>(&link));
    if (FAILED(hr) || link == nullptr) {
        return false;
    }
    link->SetPath(targetExe.c_str());
    link->SetWorkingDirectory(workingDir.c_str());
    link->SetIconLocation(targetExe.c_str(), 0);
    link->SetDescription(EdgeGlow_Text(L"EdgeGlow 坐姿疲劳提醒",
                                       L"EdgeGlow posture and fatigue reminder"));
    IPersistFile* persist = nullptr;
    const bool ok = SUCCEEDED(link->QueryInterface(IID_IPersistFile,
                                                   reinterpret_cast<void**>(&persist))) &&
                    persist != nullptr && SUCCEEDED(persist->Save(linkPath.c_str(), TRUE));
    if (persist != nullptr) {
        persist->Release();
    }
    link->Release();
    return ok;
}

void RemoveShortcut(const std::wstring& linkPath)
{
    if (GetFileAttributesW(linkPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
        DeleteFileW(linkPath.c_str());
    }
}

std::wstring DesktopShortcutPath()
{
    const std::wstring desktop = GetKnownFolder(FOLDERID_Desktop);
    return desktop.empty() ? std::wstring() : JoinPath(desktop, L"EdgeGlow.lnk");
}

std::wstring StartMenuShortcutPath()
{
    const std::wstring programs = GetKnownFolder(FOLDERID_Programs);
    return programs.empty() ? std::wstring() : JoinPath(programs, L"EdgeGlow.lnk");
}

// ---------------- Registry ----------------

bool RegWriteString(HKEY key, const wchar_t* name, const std::wstring& value)
{
    return RegSetValueExW(key, name, 0, REG_SZ,
                          reinterpret_cast<const BYTE*>(value.c_str()),
                          static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

bool RegWriteDword(HKEY key, const wchar_t* name, DWORD value)
{
    return RegSetValueExW(key, name, 0, REG_DWORD,
                          reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS;
}

bool ReadRegString(HKEY root, const wchar_t* keyPath, const wchar_t* name, std::wstring& out)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, keyPath, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buffer[2048] = {};
    DWORD size = sizeof(buffer);
    const LONG result = RegQueryValueExW(key, name, nullptr, nullptr,
                                         reinterpret_cast<BYTE*>(buffer), &size);
    RegCloseKey(key);
    if (result != ERROR_SUCCESS) {
        return false;
    }
    out.assign(buffer, size / sizeof(wchar_t));
    while (!out.empty() && out.back() == L'\0') {
        out.pop_back();
    }
    return true;
}

void SetAutoStart(const std::wstring& installDir, bool enable)
{
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        RegWriteString(key, kAppName, L"\"" + JoinPath(installDir, kExeName) + L"\" --autostart");
    } else {
        RegDeleteValueW(key, kAppName);
    }
    RegCloseKey(key);
}

void ClearAutoStartIfOwned(const std::wstring& installDir)
{
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return;
    }
    wchar_t buffer[2048] = {};
    DWORD size = sizeof(buffer);
    const LONG result = RegQueryValueExW(key, kAppName, nullptr, nullptr,
                                         reinterpret_cast<BYTE*>(buffer), &size);
    if (result == ERROR_SUCCESS) {
        std::wstring value(buffer, size / sizeof(wchar_t));
        while (!value.empty() && value.back() == L'\0') {
            value.pop_back();
        }
        const std::wstring expected = JoinPath(installDir, kExeName);
        if (_wcsnicmp(value.c_str(), expected.c_str(), expected.size()) == 0 ||
            value.find(expected) != std::wstring::npos) {
            RegDeleteValueW(key, kAppName);
        }
    }
    RegCloseKey(key);
}

// ---------------- Install / Uninstall / Portable ----------------

bool Install(const Options& opt, std::wstring& message)
{
    std::vector<PayloadEntry> entries;
    if (!LoadEmbeddedPayload(entries) || entries.empty()) {
        message = EdgeGlow_Text(L"安装程序内嵌文件损坏，无法继续。",
                                L"Setup payload is damaged. Cannot continue.");
        return false;
    }
    const std::wstring installDir = opt.installDir;
    std::wstring error;
    if (!ValidateInstallPath(installDir, error)) {
        message = error;
        return false;
    }
    const std::wstring targetExe = JoinPath(installDir, kExeName);
    StopRunningApp(targetExe);
    if (!EnsureDir(installDir)) {
        message = EdgeGlow_Text(L"无法创建安装目录：", L"Cannot create install directory: ") + installDir;
        return false;
    }

    size_t totalBytes = 0;
    if (!ExtractPayload(entries, installDir, totalBytes, error)) {
        message = error;
        return false;
    }

    // Overwrite the uninstaller so in-place upgrades always get the current version.
    // A brief retry tolerates transient locks (e.g. Defender scanning the previous
    // Uninstall.exe or the outgoing uninstaller just releasing the file).
    const std::wstring uninstallerPath = JoinPath(installDir, kUninstallExe);
    const std::wstring selfPath = GetSelfPath();
    bool copied = false;
    for (int attempt = 0; attempt < 12 && !copied; ++attempt) {
        // Remove first: replacing an in-use/mapped image via CopyFile can be denied,
        // whereas deleting the old file then creating a fresh one succeeds reliably.
        if (GetFileAttributesW(uninstallerPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
            DeleteFileW(uninstallerPath.c_str());
        }
        copied = CopyFileW(selfPath.c_str(), uninstallerPath.c_str(), FALSE) != FALSE;
        if (!copied) {
            Sleep(250);
        }
    }
    if (!copied) {
        message = EdgeGlow_Text(L"无法安装卸载程序（文件被占用），请关闭其他 EdgeGlow 窗口后重试。",
                                L"Cannot install the uninstaller because it is in use. Close EdgeGlow and retry.");
        return false;
    }
    if (!CreateShortcut(StartMenuShortcutPath(), targetExe, installDir)) {
        message = EdgeGlow_Text(L"无法创建开始菜单快捷方式。",
                                L"Cannot create the Start menu shortcut.");
        return false;
    }
    if (opt.desktopShortcut) {
        CreateShortcut(DesktopShortcutPath(), targetExe, installDir);
    }
    SetAutoStart(installDir, opt.autoStart);

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr,
                        REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &key, nullptr) ==
        ERROR_SUCCESS) {
        RegWriteString(key, kValueDisplayName, L"EdgeGlow");
        RegWriteString(key, kValueDisplayVersion, EDGEGLOW_VERSION_TEXT);
        RegWriteString(key, kValuePublisher, L"EdgeGlow");
        RegWriteString(key, kValueDisplayIcon, targetExe);
        RegWriteString(key, kValueInstallLocation, installDir);
        RegWriteString(key, kValueUninstallString, L"\"" + uninstallerPath + L"\"");
        RegWriteString(key, kValueQuietUninstall, L"\"" + uninstallerPath + L"\" --uninstall /S");
        RegWriteDword(key, kValueEstimatedSize, static_cast<DWORD>(totalBytes / 1024 + 1));
        RegWriteDword(key, kValueNoModify, 1);
        RegWriteDword(key, kValueNoRepair, 1);
        RegWriteDword(key, kValueDesktopShortcut, opt.desktopShortcut ? 1 : 0);
        RegWriteDword(key, kValueAutoStart, opt.autoStart ? 1 : 0);
        RegCloseKey(key);
    }
    message = EdgeGlow_Text(L"EdgeGlow " EDGEGLOW_VERSION_TEXT L" 已安装到：\r\n",
                            L"EdgeGlow " EDGEGLOW_VERSION_TEXT L" was installed to:\r\n") + installDir;
    return true;
}

void ScheduleDirectoryRemoval(const std::wstring& dir, DWORD pid)
{
    wchar_t tempPath[MAX_PATH] = {};
    if (GetTempPathW(MAX_PATH, tempPath) == 0) {
        return;
    }
    const std::wstring cmdPath = JoinPath(tempPath, L"EdgeGlow_cleanup.cmd");
    HANDLE file = CreateFileW(cmdPath.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return;
    }
    std::string content = "@echo off\r\n:wait\r\n";
    content += "tasklist /FI \"PID eq " + std::to_string(pid) + "\" | findstr /I \"" +
               std::to_string(pid) + "\" >nul 2>nul\r\n";
    content += "if not errorlevel 1 (ping -n 2 127.0.0.1 >nul & goto wait)\r\n";
    int wideLen = WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (wideLen > 1) {
        std::string dirUtf8(static_cast<size_t>(wideLen) - 1, '\0');
        WideCharToMultiByte(CP_UTF8, 0, dir.c_str(), -1, &dirUtf8[0], wideLen, nullptr, nullptr);
        content += "rmdir /s /q \"" + dirUtf8 + "\"\r\n";
    }
    content += "del /f /q \"%~f0\"\r\n";
    DWORD written = 0;
    WriteFile(file, content.data(), static_cast<DWORD>(content.size()), &written, nullptr);
    CloseHandle(file);

    SHELLEXECUTEINFOW sei{};
    sei.cbSize = sizeof(sei);
    sei.lpFile = L"cmd.exe";
    std::wstring params = L"/c \"" + cmdPath + L"\"";
    sei.lpParameters = params.c_str();
    sei.nShow = SW_HIDE;
    sei.fMask = SEE_MASK_NO_CONSOLE;
    ShellExecuteExW(&sei);
}

bool Uninstall(std::wstring& message)
{
    std::wstring installDir;
    if (!ReadRegString(HKEY_CURRENT_USER, kUninstallKey, kValueInstallLocation, installDir) ||
        installDir.empty()) {
        const std::wstring self = GetSelfPath();
        const size_t slash = self.find_last_of(L'\\');
        installDir = slash == std::wstring::npos ? std::wstring() : self.substr(0, slash);
    }
    if (installDir.empty()) {
        message = EdgeGlow_Text(L"无法确定安装目录。",
                                L"Cannot determine the install directory.");
        return false;
    }
    StopRunningApp(JoinPath(installDir, kExeName));
    RemoveShortcut(StartMenuShortcutPath());
    RemoveShortcut(DesktopShortcutPath());
    ClearAutoStartIfOwned(installDir);

    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, kValueAutoStart);
        RegDeleteValueW(key, kValueDesktopShortcut);
        RegCloseKey(key);
    }
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);
    ScheduleDirectoryRemoval(installDir, GetCurrentProcessId());
    message = EdgeGlow_Text(L"EdgeGlow 已成功卸载。",
                            L"EdgeGlow was removed successfully.");
    return true;
}

bool RunPortable(std::wstring& message)
{
    // 串行化便携启动器，避免连续双击时两个启动器同时解压造成文件冲突。
    NamedMutex launcher(L"Local\\EdgeGlow.PortableLauncher", 15000);
    if (!launcher.owned) {
        message = EdgeGlow_Text(L"便携版正在初始化，请稍后重试。",
                                L"Portable mode is initializing. Please retry.");
        return false;
    }

    const uint8_t* payloadData = nullptr;
    size_t payloadSize = 0;
    if (!GetEmbeddedPayloadView(payloadData, payloadSize)) {
        message = EdgeGlow_Text(L"便携包内嵌文件损坏，无法运行。",
                                L"Portable payload is damaged. Cannot run.");
        return false;
    }
    const std::wstring dir = PortableDir();
    if (dir.empty() || !EnsureDir(dir)) {
        message = EdgeGlow_Text(L"无法创建便携运行目录。",
                                L"Cannot create the portable runtime directory.");
        return false;
    }
    const std::wstring marker = JoinPath(dir, L"portable.version");
    const std::wstring targetExe = JoinPath(dir, kExeName);
    const std::string expectedMarker = BuildPortableMarker(payloadData, payloadSize);
    const bool upToDate =
        ReadMarkerText(marker) == expectedMarker &&
        GetFileAttributesW(targetExe.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!upToDate) {
        std::vector<PayloadEntry> entries;
        if (!ParsePayload(payloadData, payloadSize, entries) || entries.empty()) {
            message = EdgeGlow_Text(L"便携包内嵌文件损坏，无法运行。",
                                    L"Portable payload is damaged. Cannot run.");
            return false;
        }
        StopRunningApp(targetExe);
        size_t bytes = 0;
        std::wstring error;
        if (!ExtractPayload(entries, dir, bytes, error)) {
            message = error;
            return false;
        }
        if (!WriteFileAtomic(marker,
                             reinterpret_cast<const uint8_t*>(expectedMarker.data()),
                             expectedMarker.size())) {
            message = EdgeGlow_Text(L"无法写入便携版版本标记。",
                                    L"Cannot write the portable version marker.");
            return false;
        }
    }
    ShellExecuteW(nullptr, L"open", targetExe.c_str(), L"--portable",
                  dir.c_str(), SW_SHOWNORMAL);
    message = EdgeGlow_Text(L"EdgeGlow 便携版已启动。",
                            L"EdgeGlow portable edition has started.");
    return true;
}

// ---------------- Dark GDI+ UI ----------------

void FillRoundRect(Graphics& g, const RectF& rect, float radius, Brush* brush)
{
    GraphicsPath path;
    const float d = radius * 2.0f;
    path.AddArc(rect.X, rect.Y, d, d, 180.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - d, rect.Y, d, d, 270.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - d, rect.Y + rect.Height - d, d, d, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.Y + rect.Height - d, d, d, 90.0f, 90.0f);
    path.CloseFigure();
    g.FillPath(brush, &path);
}

void DrawText(Graphics& g, const wchar_t* text, const RectF& rect, Font* font,
              const Color& color, StringAlignment align = StringAlignmentNear)
{
    if (font == nullptr || text == nullptr) {
        return;
    }
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(align);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(text, -1, font, rect, &format, &brush);
}

void DrawWrappedText(Graphics& g, const wchar_t* text, const RectF& rect, Font* font,
                     const Color& color)
{
    if (font == nullptr || text == nullptr) {
        return;
    }
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(StringAlignmentNear);
    format.SetLineAlignment(StringAlignmentNear);
    g.DrawString(text, -1, font, rect, &format, &brush);
}

void DrawButton(Graphics& g, const RectF& rect, const wchar_t* text, bool primary,
                bool hovered, bool enabled)
{
    if (!enabled) {
        SolidBrush bg(Color(255, 30, 33, 40));
        FillRoundRect(g, rect, 8.0f, &bg);
        DrawText(g, text, rect, g_state.bodyFont, kTextMuted, StringAlignmentCenter);
        return;
    }
    if (primary) {
        LinearGradientBrush bg(PointF(rect.X, rect.Y),
                               PointF(rect.X + rect.Width, rect.Y + rect.Height),
                               hovered ? Color(255, 255, 120, 120) : kAccentA,
                               hovered ? Color(255, 245, 65, 65) : kAccentB);
        FillRoundRect(g, rect, 8.0f, &bg);
        DrawText(g, text, rect, g_state.bodyFont, Color(255, 255, 255, 255),
                 StringAlignmentCenter);
    } else {
        SolidBrush bg(hovered ? kCardHover : kCard);
        FillRoundRect(g, rect, 8.0f, &bg);
        Pen border(kCardBorder, 1.0f);
        g.DrawRectangle(&border, rect.X, rect.Y, rect.Width, rect.Height);
        DrawText(g, text, rect, g_state.bodyFont, kTextPrimary, StringAlignmentCenter);
    }
}

void DrawCheckBox(Graphics& g, const RectF& box, const wchar_t* label, bool checked,
                  bool hovered)
{
    SolidBrush bg(kInputBg);
    FillRoundRect(g, box, 4.0f, &bg);
    Pen border(hovered ? kAccentA : kCardBorder, 1.4f);
    g.DrawRectangle(&border, box.X, box.Y, box.Width, box.Height);
    if (checked) {
        LinearGradientBrush fill(PointF(box.X, box.Y),
                                 PointF(box.X + box.Width, box.Y + box.Height),
                                 kAccentA, kAccentB);
        FillRoundRect(g, RectF(box.X + 3, box.Y + 3, box.Width - 6, box.Height - 6), 2.0f, &fill);
    }
    const RectF labelRect(box.X + box.Width + 10, box.Y - 2, 220, box.Height + 4);
    DrawText(g, label, labelRect, g_state.bodyFont, kTextPrimary);
}

void BuildHitRects()
{
    const float m = 24.0f;
    const float w = static_cast<float>(kWindowW);
    if (g_state.opt.mode == Mode::Install) {
        g_state.rects[HitPath] = RectF(m, 132, 374, 36);
        g_state.rects[HitBrowse] = RectF(m + 384, 132, 88, 36);
        g_state.rects[HitDesktop] = RectF(m, 190, 18, 18);
        g_state.rects[HitAutoStart] = RectF(m + 236, 190, 18, 18);
    } else {
        g_state.rects[HitPath] = RectF(m, 140, w - 2 * m, 36);
    }
    g_state.rects[HitLaunch] = RectF(m, 354, 18, 18);
    g_state.rects[HitCancel] = RectF(w - m - 328, 392, 152, 38);
    g_state.rects[HitAction] = RectF(w - m - 164, 392, 164, 38);
}

void Render(Graphics& g, int width, int height)
{
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

    LinearGradientBrush bg(PointF(0, 0), PointF(0, static_cast<float>(height)),
                           kBgTop, kBgBottom);
    g.FillRectangle(&bg, 0, 0, width, height);

    const float m = 24.0f;
    const float w = static_cast<float>(width);
    const bool install = g_state.opt.mode == Mode::Install;

    // Header
    if (g_state.icon != nullptr) {
        Bitmap* iconBmp = Bitmap::FromHICON(g_state.icon);
        if (iconBmp != nullptr) {
            g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
            g.DrawImage(iconBmp, RectF(m, 22, 40, 40));
            delete iconBmp;
        }
    }
    DrawText(g, EdgeGlow_Text(
                    install ? L"EdgeGlow 安装程序" : L"EdgeGlow 卸载程序",
                    install ? L"EdgeGlow Setup" : L"EdgeGlow Uninstaller"),
             RectF(m + 52, 20, 300, 24), g_state.titleFont, kTextPrimary);
    DrawText(g, install
                    ? EdgeGlow_Text(L"EdgeGlow " EDGEGLOW_VERSION_TEXT L" · 坐姿疲劳提醒",
                                    L"EdgeGlow " EDGEGLOW_VERSION_TEXT L" · posture reminder")
                    : EdgeGlow_Text(L"移除 EdgeGlow " EDGEGLOW_VERSION_TEXT,
                                    L"Remove EdgeGlow " EDGEGLOW_VERSION_TEXT),
             RectF(m + 52, 44, 300, 20), g_state.smallFont, kTextSecondary);

    Pen divider(Color(255, 43, 47, 58), 1.0f);
    g.DrawLine(&divider, m, 84.0f, w - m, 84.0f);

    if (install) {
        DrawText(g, EdgeGlow_Text(L"安装位置", L"Install location"),
                 RectF(m, 104, 200, 20), g_state.labelFont, kTextSecondary);
        SolidBrush inputBg(kInputBg);
        FillRoundRect(g, g_state.rects[HitPath], 8.0f, &inputBg);
        Pen inputBorder(g_state.pathFocused ? kAccentA : kCardBorder, 1.2f);
        g.DrawRectangle(&inputBorder, g_state.rects[HitPath].X, g_state.rects[HitPath].Y,
                        g_state.rects[HitPath].Width, g_state.rects[HitPath].Height);
        DrawText(g, g_state.pathText.c_str(),
                 RectF(g_state.rects[HitPath].X + 10, g_state.rects[HitPath].Y,
                       g_state.rects[HitPath].Width - 20, g_state.rects[HitPath].Height),
                 g_state.bodyFont, kTextPrimary);
        DrawButton(g, g_state.rects[HitBrowse],
                   EdgeGlow_Text(L"浏览", L"Browse"), false,
                   g_state.hover == HitBrowse && g_state.phase == Phase::Ready,
                   g_state.phase == Phase::Ready);

        DrawCheckBox(g, g_state.rects[HitDesktop],
                     EdgeGlow_Text(L"创建桌面快捷方式", L"Create desktop shortcut"),
                     g_state.desktopChecked, g_state.hover == HitDesktop);
        DrawCheckBox(g, g_state.rects[HitAutoStart],
                     EdgeGlow_Text(L"开机自动启动", L"Start at login"),
                     g_state.autoStartChecked, g_state.hover == HitAutoStart);
        DrawText(g, EdgeGlow_Text(L"无需管理员权限 · 可在「设置 → 应用」中随时卸载",
                                  L"No administrator required · uninstall from Settings"),
                 RectF(m, 222, w - 2 * m, 20), g_state.smallFont, kTextMuted);
    } else {
        DrawText(g, EdgeGlow_Text(L"将卸载以下位置的程序及快捷方式、开机启动项：",
                                  L"The following app, shortcuts, and startup entry will be removed:"),
                 RectF(m, 102, w - 2 * m, 24), g_state.bodyFont, kTextPrimary);
        SolidBrush inputBg(kInputBg);
        FillRoundRect(g, g_state.rects[HitPath], 8.0f, &inputBg);
        Pen inputBorder(kCardBorder, 1.2f);
        g.DrawRectangle(&inputBorder, g_state.rects[HitPath].X, g_state.rects[HitPath].Y,
                        g_state.rects[HitPath].Width, g_state.rects[HitPath].Height);
        DrawText(g, g_state.pathText.c_str(),
                 RectF(g_state.rects[HitPath].X + 10, g_state.rects[HitPath].Y,
                       g_state.rects[HitPath].Width - 20, g_state.rects[HitPath].Height),
                 g_state.bodyFont, kTextSecondary);
        DrawText(g, EdgeGlow_Text(L"此操作不可撤销，请确认后继续。",
                                  L"This action cannot be undone. Confirm to continue."),
                 RectF(m, 188, w - 2 * m, 20), g_state.smallFont, kTextMuted);
    }

    // Progress bar
    const RectF bar(m, 246, w - 2 * m, 8);
    SolidBrush barBg(kInputBg);
    FillRoundRect(g, bar, 4.0f, &barBg);
    if (g_state.progress > 0) {
        LinearGradientBrush barFill(PointF(bar.X, bar.Y), PointF(bar.X + bar.Width, bar.Y),
                                    kAccentA, kAccentB);
        FillRoundRect(g, RectF(bar.X, bar.Y, bar.Width * g_state.progress / 100.0f, bar.Height),
                      4.0f, &barFill);
    }

    // Status
    const Color statusColor = (g_state.phase == Phase::Failed)
                                  ? kRed
                                  : (g_state.phase == Phase::Done ? kGreen : kTextSecondary);
    DrawWrappedText(g, g_state.statusText.c_str(),
                    RectF(m, 268, w - 2 * m, 74), g_state.smallFont, statusColor);

    if (install && g_state.phase == Phase::Done) {
        DrawCheckBox(g, g_state.rects[HitLaunch],
                     EdgeGlow_Text(L"安装完成后启动 EdgeGlow",
                                   L"Launch EdgeGlow after setup"),
                     g_state.launchChecked, g_state.hover == HitLaunch);
    }

    const bool busy = g_state.phase == Phase::Busy;
    const wchar_t* actionLabel = busy
        ? EdgeGlow_Text(L"请稍候...", L"Please wait...")
        : (g_state.phase == Phase::Failed
               ? EdgeGlow_Text(L"重试", L"Retry")
               : (g_state.phase == Phase::Done
                      ? EdgeGlow_Text(L"完成", L"Finish")
                      : (install
                             ? EdgeGlow_Text(L"立即安装", L"Install")
                             : (g_state.uninstallArmed
                                    ? EdgeGlow_Text(L"再次点击确认卸载",
                                                    L"Click again to confirm")
                                    : EdgeGlow_Text(L"立即卸载", L"Uninstall")))));
    DrawButton(g, g_state.rects[HitCancel],
               EdgeGlow_Text(L"取消", L"Cancel"), false,
               g_state.hover == HitCancel, !busy);
    DrawButton(g, g_state.rects[HitAction], actionLabel, true,
               g_state.hover == HitAction, !busy);
}

void SetStatus(const std::wstring& text, int progress)
{
    g_state.statusText = text;
    g_state.progress = progress;
    if (g_state.hwnd != nullptr) {
        InvalidateRect(g_state.hwnd, nullptr, FALSE);
    }
}

int HitTest(int x, int y)
{
    for (int i = 0; i < 8; ++i) {
        const RectF& r = g_state.rects[i];
        if (r.Width > 0 && r.Height > 0 &&
            static_cast<float>(x) >= r.X && static_cast<float>(x) <= r.X + r.Width &&
            static_cast<float>(y) >= r.Y && static_cast<float>(y) <= r.Y + r.Height) {
            return i;
        }
    }
    return HitNone;
}

bool CreateFonts()
{
    static const wchar_t* const families[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"Arial"
    };
    for (const wchar_t* name : families) {
        FontFamily* family = new FontFamily(name);
        if (family->GetLastStatus() == Ok) {
            g_state.family = family;
            break;
        }
        delete family;
    }
    if (g_state.family == nullptr) {
        return false;
    }
    g_state.titleFont = new Font(g_state.family, 18.0f, FontStyleBold, UnitPixel);
    g_state.bodyFont = new Font(g_state.family, 13.0f, FontStyleRegular, UnitPixel);
    g_state.labelFont = new Font(g_state.family, 11.0f, FontStyleBold, UnitPixel);
    g_state.smallFont = new Font(g_state.family, 11.0f, FontStyleRegular, UnitPixel);
    return true;
}

void DestroyResources()
{
    delete g_state.titleFont;   g_state.titleFont = nullptr;
    delete g_state.bodyFont;    g_state.bodyFont = nullptr;
    delete g_state.labelFont;   g_state.labelFont = nullptr;
    delete g_state.smallFont;   g_state.smallFont = nullptr;
    delete g_state.family;      g_state.family = nullptr;
    delete g_state.backbuffer;  g_state.backbuffer = nullptr;
    g_state.backW = 0;
    g_state.backH = 0;
    if (g_state.icon != nullptr) {
        DestroyIcon(g_state.icon);
        g_state.icon = nullptr;
    }
}

void BrowseDirectory()
{
    IFileDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                IID_IFileDialog, reinterpret_cast<void**>(&dialog))) ||
        dialog == nullptr) {
        return;
    }
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    if (SUCCEEDED(dialog->Show(g_state.hwnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item != nullptr) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path != nullptr) {
                g_state.pathText = path;
                CoTaskMemFree(path);
                InvalidateRect(g_state.hwnd, nullptr, FALSE);
            }
            item->Release();
        }
    }
    dialog->Release();
}

void RunAction()
{
    const bool install = g_state.opt.mode == Mode::Install;
    if (g_state.phase == Phase::Done) {
        if (install && g_state.launchChecked) {
            ShellExecuteW(nullptr, L"open",
                          JoinPath(g_state.opt.installDir, kExeName).c_str(),
                          L"--show", g_state.opt.installDir.c_str(), SW_SHOWNORMAL);
        }
        DestroyWindow(g_state.hwnd);
        return;
    }
    if (g_state.phase == Phase::Busy) {
        return;
    }
    if (!install && !g_state.uninstallArmed) {
        g_state.uninstallArmed = true;
        g_state.armTick = GetTickCount64();
        SetStatus(EdgeGlow_Text(L"请再次点击「再次点击确认卸载」以继续。",
                                L"Click \"Uninstall\" again to confirm."),
                  g_state.progress);
        return;
    }
    g_state.uninstallArmed = false;
    g_state.pathFocused = false;
    g_state.phase = Phase::Busy;
    SetStatus(EdgeGlow_Text(L"正在准备...", L"Preparing..."), 0);

    bool ok = false;
    std::wstring message;
    if (install) {
        g_state.opt.installDir = g_state.pathText;
        g_state.opt.desktopShortcut = g_state.desktopChecked;
        g_state.opt.autoStart = g_state.autoStartChecked;
        for (int p = 5; p <= 95; p += 30) {
            SetStatus(EdgeGlow_Text(L"正在安装，请稍候...", L"Installing, please wait..."), p);
            Sleep(40);
        }
        ok = Install(g_state.opt, message);
    } else {
        SetStatus(EdgeGlow_Text(L"正在卸载，请稍候...", L"Uninstalling, please wait..."), 50);
        ok = Uninstall(message);
    }
    g_state.phase = ok ? Phase::Done : Phase::Failed;
    SetStatus(message, ok ? 100 : g_state.progress);
}

LRESULT CALLBACK SetupWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CREATE: {
        g_state.hwnd = hwnd;
        g_state.icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_SETUP_ICON));
        if (!CreateFonts()) {
            return -1;
        }
        g_state.pathText =
            (g_state.opt.mode == Mode::Install) ? DefaultInstallDir()
                                                : g_state.opt.installDir;
        if (g_state.opt.mode != Mode::Install) {
            SetStatus(EdgeGlow_Text(L"确认要卸载 EdgeGlow 吗？",
                                    L"Confirm EdgeGlow uninstall?"), 0);
        } else {
            SetStatus(EdgeGlow_Text(L"准备就绪，点击「立即安装」开始。",
                                    L"Ready. Click Install to continue."), 0);
        }
        BuildHitRects();
        const int radius = 14;
        HRGN region = CreateRoundRectRgn(0, 0, kWindowW + 1, kWindowH + 1,
                                         radius * 2, radius * 2);
        if (region != nullptr) {
            SetWindowRgn(hwnd, region, TRUE);
        }
        return 0;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);
        const int w = client.right, h = client.bottom;
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, w, h);
        HGDIOBJ old = SelectObject(mem, bmp);
        {
            Graphics g(mem);
            Render(g, w, h);
        }
        BitBlt(dc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE: {
        const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        const int hit = HitTest(x, y);
        if (hit != g_state.hover) {
            g_state.hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        HCURSOR cursor = LoadCursorW(nullptr, IDC_ARROW);
        if (hit == HitPath) {
            cursor = LoadCursorW(nullptr, IDC_IBEAM);
        } else if (hit != HitNone && g_state.phase != Phase::Busy) {
            cursor = LoadCursorW(nullptr, IDC_HAND);
        }
        SetCursor(cursor);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        g_state.pressed = HitTest(x, y);
        SetFocus(hwnd);
        if (g_state.pressed == HitPath && g_state.opt.mode == Mode::Install &&
            g_state.phase != Phase::Busy && g_state.phase != Phase::Done) {
            g_state.pathFocused = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const int x = GET_X_LPARAM(lParam), y = GET_Y_LPARAM(lParam);
        const int hit = HitTest(x, y);
        const int pressed = g_state.pressed;
        g_state.pressed = HitNone;
        if (hit != pressed || hit == HitNone || g_state.phase == Phase::Busy) {
            return 0;
        }
        if (hit == HitPath && g_state.opt.mode == Mode::Install &&
            g_state.phase != Phase::Done) {
            g_state.pathFocused = true;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (hit == HitBrowse && g_state.phase == Phase::Ready) {
            BrowseDirectory();
        } else if (hit == HitDesktop && g_state.phase == Phase::Ready) {
            g_state.desktopChecked = !g_state.desktopChecked;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (hit == HitAutoStart && g_state.phase == Phase::Ready) {
            g_state.autoStartChecked = !g_state.autoStartChecked;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (hit == HitLaunch && g_state.phase == Phase::Done) {
            g_state.launchChecked = !g_state.launchChecked;
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (hit == HitAction) {
            RunAction();
        } else if (hit == HitCancel) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CHAR: {
        if (!g_state.pathFocused || g_state.opt.mode != Mode::Install ||
            g_state.phase == Phase::Busy || g_state.phase == Phase::Done) {
            return 0;
        }
        const wchar_t ch = static_cast<wchar_t>(wParam);
        if (ch == VK_RETURN) {
            RunAction();
        } else if (ch == VK_BACK && !g_state.pathText.empty()) {
            g_state.pathText.pop_back();
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (ch >= 32 && ch != 127 && g_state.pathText.size() < MAX_PATH - 64) {
            g_state.pathText.push_back(ch);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_KEYDOWN: {
        if (wParam == VK_ESCAPE && g_state.phase != Phase::Busy) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (wParam == 'V' && (GetKeyState(VK_CONTROL) & 0x8000) && g_state.pathFocused &&
            g_state.phase != Phase::Busy && g_state.phase != Phase::Done &&
            OpenClipboard(hwnd)) {
            HANDLE data = GetClipboardData(CF_UNICODETEXT);
            if (data != nullptr) {
                const wchar_t* text = static_cast<const wchar_t*>(GlobalLock(data));
                if (text != nullptr) {
                    std::wstring addition(text);
                    const size_t space = MAX_PATH - 64 - g_state.pathText.size();
                    g_state.pathText += addition.substr(0, space);
                    GlobalUnlock(data);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            CloseClipboard();
            return 0;
        }
        return 0;
    }
    case WM_TIMER:
        if (g_state.uninstallArmed && GetTickCount64() - g_state.armTick > 5000) {
            g_state.uninstallArmed = false;
            SetStatus(EdgeGlow_Text(L"确认要卸载 EdgeGlow 吗？",
                                    L"Confirm EdgeGlow uninstall?"), 0);
        }
        return 0;
    case WM_NCHITTEST: {
        const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT win{};
        GetWindowRect(hwnd, &win);
        const int x = pt.x - win.left, y = pt.y - win.top;
        if (y >= 0 && y < 84 && x >= 0 && x < kWindowW) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_CLOSE:
        if (g_state.phase != Phase::Busy) {
            DestroyWindow(hwnd);
        }
        return 0;
    case WM_DESTROY:
        DestroyResources();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool ParseCommandLine(Options& opt)
{
    const std::wstring self = GetSelfPath();
    const size_t slash = self.find_last_of(L'\\');
    const std::wstring fileName = slash == std::wstring::npos ? self : self.substr(slash + 1);
    if (_wcsicmp(fileName.c_str(), kUninstallExe) == 0 || fileName.find(L"Uninstall") != std::wstring::npos) {
        opt.mode = Mode::Uninstall;
    }
    if (fileName.find(L"Portable") != std::wstring::npos) {
        opt.mode = Mode::Portable;
    }

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        return true;
    }
    std::wstring dirOverride;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg(argv[i]);
        if (_wcsicmp(arg.c_str(), L"--uninstall") == 0) {
            opt.mode = Mode::Uninstall;
        } else if (_wcsicmp(arg.c_str(), L"--portable") == 0) {
            opt.mode = Mode::Portable;
        } else if (_wcsicmp(arg.c_str(), L"/S") == 0 ||
                   _wcsicmp(arg.c_str(), L"--silent") == 0) {
            opt.silent = true;
        } else if (_wcsicmp(arg.c_str(), L"--no-desktop") == 0) {
            opt.desktopShortcut = false;
        } else if (_wcsicmp(arg.c_str(), L"--no-autostart") == 0) {
            opt.autoStart = false;
        } else if (_wcsicmp(arg.c_str(), L"--run") == 0) {
            opt.runAfterInstall = true;
        } else if (arg.rfind(L"--dir=", 0) == 0) {
            dirOverride = arg.substr(6);
        }
    }
    LocalFree(argv);
    opt.installDir = dirOverride.empty() ? DefaultInstallDir() : dirOverride;
    return true;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int showCmd)
{
    Options& opt = g_state.opt;
    ParseCommandLine(opt);

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    GdiplusStartupInput gdiInput;
    ULONG_PTR gdiToken = 0;
    const Status gdiStatus = GdiplusStartup(&gdiToken, &gdiInput, nullptr);

    if (opt.silent || opt.mode == Mode::Portable) {
        std::wstring message;
        bool ok = false;
        if (opt.mode == Mode::Portable) {
            ok = RunPortable(message);
        } else if (opt.mode == Mode::Install) {
            ok = Install(opt, message);
        } else {
            ok = Uninstall(message);
        }
        if (ok && opt.mode == Mode::Install && opt.silent && opt.runAfterInstall) {
            // 应用内更新：静默安装完成后自动启动新版本（低摩擦重启）。
            const std::wstring installedExe = JoinPath(opt.installDir, kExeName);
            (void)ShellExecuteW(nullptr, L"open", installedExe.c_str(), nullptr,
                                opt.installDir.c_str(), SW_SHOWNORMAL);
        }
        if (!ok) {
            OutputDebugStringW(message.c_str());
            if (opt.silent) {
                HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
                if (err != INVALID_HANDLE_VALUE && err != nullptr) {
                    DWORD written = 0;
                    const int len = WideCharToMultiByte(CP_UTF8, 0, message.c_str(), -1,
                                                        nullptr, 0, nullptr, nullptr);
                    std::string utf8(static_cast<size_t>(len > 1 ? len - 1 : 0), '\0');
                    if (len > 1) {
                        WideCharToMultiByte(CP_UTF8, 0, message.c_str(), -1,
                                            &utf8[0], len, nullptr, nullptr);
                    }
                    WriteFile(err, utf8.c_str(), static_cast<DWORD>(utf8.size()), &written, nullptr);
                }
            } else {
                MessageBoxW(nullptr, message.c_str(), L"EdgeGlow", MB_OK | MB_ICONERROR);
            }
        }
        GdiplusShutdown(gdiToken);
        CoUninitialize();
        return ok ? 0 : 1;
    }

    if (gdiStatus != Ok) {
        CoUninitialize();
        return 1;
    }
    SetProcessDPIAware();

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = SetupWndProc;
    wc.hInstance = hInstance;
    wc.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_SETUP_ICON));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = L"EdgeGlowSetupWindow";
    if (RegisterClassExW(&wc) == 0) {
        GdiplusShutdown(gdiToken);
        CoUninitialize();
        return 1;
    }

    const int x = (GetSystemMetrics(SM_CXSCREEN) - kWindowW) / 2;
    const int y = (GetSystemMetrics(SM_CYSCREEN) - kWindowH) / 2;
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_POPUP,
                                x, y, kWindowW, kWindowH,
                                nullptr, nullptr, hInstance, nullptr);
    if (hwnd == nullptr) {
        GdiplusShutdown(gdiToken);
        CoUninitialize();
        return 1;
    }
    SetTimer(hwnd, 1, 200, nullptr);
    ShowWindow(hwnd, showCmd);
    UpdateWindow(hwnd);

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    GdiplusShutdown(gdiToken);
    CoUninitialize();
    return 0;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrev, LPSTR, int showCmd)
{
    return wWinMain(hInstance, hPrev, nullptr, showCmd);
}
