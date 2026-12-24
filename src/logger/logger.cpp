#include "logger.h"

#include <windows.h>

#include <atomic>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace {

const size_t kMaxLineLength = 2048;
// 单日志文件上限，默认 8 MiB，超过后轮转为 .1（最多保留两份，避免磁盘与诊断包无限增长）。
const LONGLONG kDefaultMaxLogBytes = 8LL * 1024 * 1024;
const LONGLONG kMinMaxLogBytes = 4096;
const LONGLONG kHardMaxLogBytes = 64LL * 1024 * 1024;
LONGLONG g_max_log_bytes = kDefaultMaxLogBytes;

SRWLOCK g_lock = SRWLOCK_INIT;
HANDLE g_file = INVALID_HANDLE_VALUE;
int g_file_day_key = -1;
std::atomic<int> g_level{LOG_LEVEL_INFO};
bool g_initialized = false;

wchar_t g_base_dir[MAX_PATH] = {};
wchar_t g_log_dir[MAX_PATH] = {};
wchar_t g_current_file[MAX_PATH] = {};

LogRecentEntry g_recent[EG_LOG_RECENT_CAPACITY] = {};
int g_recent_head = 0;
int g_recent_count = 0;

const wchar_t* LevelName(LogLevel level)
{
    switch (level) {
    case LOG_LEVEL_TRACE: return L"TRACE";
    case LOG_LEVEL_DEBUG: return L"DEBUG";
    case LOG_LEVEL_INFO:  return L"INFO";
    case LOG_LEVEL_WARN:  return L"WARN";
    case LOG_LEVEL_ERROR: return L"ERROR";
    default:              return L"INFO";
    }
}

void TrimTrailingNewlines(wchar_t* text)
{
    size_t length = wcslen(text);
    while (length > 0 && (text[length - 1] == L'\r' || text[length - 1] == L'\n')) {
        text[length - 1] = L'\0';
        --length;
    }
}

void CloseFileLocked()
{
    if (g_file != INVALID_HANDLE_VALUE) {
        CloseHandle(g_file);
        g_file = INVALID_HANDLE_VALUE;
    }
    g_file_day_key = -1;
}

bool EnsureLogFileLocked(const SYSTEMTIME* now)
{
    const int day_key = (int)now->wYear * 10000 + (int)now->wMonth * 100 + (int)now->wDay;
    if (g_file != INVALID_HANDLE_VALUE && g_file_day_key == day_key) {
        return true;
    }

    CloseFileLocked();
    if (g_log_dir[0] == L'\0') {
        return false;
    }

    swprintf(g_current_file, MAX_PATH, L"%ls\\edgeglow-%04u%02u%02u.log",
             g_log_dir, now->wYear, now->wMonth, now->wDay);
    g_file = CreateFileW(g_current_file, FILE_APPEND_DATA,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                         OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_file == INVALID_HANDLE_VALUE) {
        return false;
    }
    g_file_day_key = day_key;
    return true;
}

// 达到单文件上限时轮转：当前文件 -> .1（覆盖旧 .1），随后重新打开新文件。
void RotateLogFileLocked(const SYSTEMTIME* now)
{
    if (g_file != INVALID_HANDLE_VALUE) {
        CloseFileLocked();
    }
    if (g_current_file[0] == L'\0') {
        return;
    }
    wchar_t backup[MAX_PATH] = {};
    if (swprintf(backup, MAX_PATH, L"%ls.1", g_current_file) < 0) {
        return;
    }
    (void)DeleteFileW(backup);
    (void)MoveFileExW(g_current_file, backup, MOVEFILE_REPLACE_EXISTING);
    (void)EnsureLogFileLocked(now);
}

} // namespace

bool Log_EnsureDirectory(const wchar_t* path)
{
    if (path == nullptr || path[0] == L'\0') {
        return false;
    }
    const size_t length = wcslen(path);
    if (length >= MAX_PATH) {
        return false;
    }

    wchar_t buffer[MAX_PATH];
    wcscpy(buffer, path);
    for (size_t i = 0; i < length; ++i) {
        if (buffer[i] == L'\\' || buffer[i] == L'/') {
            if (i == 2 && buffer[1] == L':') {
                continue;
            }
            const wchar_t saved = buffer[i];
            buffer[i] = L'\0';
            if (buffer[0] != L'\0') {
                (void)CreateDirectoryW(buffer, nullptr);
            }
            buffer[i] = saved;
        }
    }
    if (CreateDirectoryW(buffer, nullptr)) {
        return true;
    }
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

void Log_Init(void)
{
    AcquireSRWLockExclusive(&g_lock);
    CloseFileLocked();

    wchar_t local_app_data[MAX_PATH] = {};
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_app_data, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        length = GetTempPathW(MAX_PATH, local_app_data);
        if (length > 0 && length < MAX_PATH) {
            if (local_app_data[length - 1] == L'\\' || local_app_data[length - 1] == L'/') {
                local_app_data[length - 1] = L'\0';
            }
        }
    }
    if (local_app_data[0] == L'\0') {
        wcscpy(local_app_data, L".");
    }

    swprintf(g_base_dir, MAX_PATH, L"%ls\\EdgeGlow", local_app_data);
    swprintf(g_log_dir, MAX_PATH, L"%ls\\logs", g_base_dir);
    g_current_file[0] = L'\0';
    g_recent_head = 0;
    g_recent_count = 0;
    g_initialized = true;

    ReleaseSRWLockExclusive(&g_lock);

    (void)Log_EnsureDirectory(g_base_dir);
    (void)Log_EnsureDirectory(g_log_dir);
}

void Log_Shutdown(void)
{
    AcquireSRWLockExclusive(&g_lock);
    CloseFileLocked();
    g_initialized = false;
    g_log_dir[0] = L'\0';
    g_base_dir[0] = L'\0';
    ReleaseSRWLockExclusive(&g_lock);
}

void Log_SetLevel(LogLevel level)
{
    g_level.store((int)level);
}

LogLevel Log_GetLevel(void)
{
    return (LogLevel)g_level.load();
}

const wchar_t* Log_GetLevelName(void)
{
    return LevelName(Log_GetLevel());
}

const wchar_t* Log_GetBaseDirectory(void)
{
    return g_base_dir;
}

const wchar_t* Log_GetDirectory(void)
{
    return g_log_dir;
}

const wchar_t* Log_GetCurrentFilePath(void)
{
    return g_current_file;
}

void Log_Write(LogLevel level, const wchar_t* fmt, ...)
{
    if (fmt == nullptr) {
        return;
    }
    if ((int)level < g_level.load()) {
        return;
    }

    wchar_t message[1024] = {};
    va_list args;
    va_start(args, fmt);
    vswprintf(message, 1024, fmt, args);
    va_end(args);
    message[1023] = L'\0';

    SYSTEMTIME now = {};
    GetLocalTime(&now);

    wchar_t line[kMaxLineLength] = {};
    swprintf(line, kMaxLineLength,
             L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%ls] [T%04lu] %ls\r\n",
             now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
             now.wMilliseconds, LevelName(level),
             (unsigned long)GetCurrentThreadId(), message);

    OutputDebugStringW(line);

    AcquireSRWLockExclusive(&g_lock);
    {
        const int index = g_recent_head;
        g_recent[index].hour = now.wHour;
        g_recent[index].minute = now.wMinute;
        g_recent[index].second = now.wSecond;
        g_recent[index].level = (int)level;
        wcsncpy(g_recent[index].message, message, EG_LOG_MESSAGE_CAPACITY - 1);
        g_recent[index].message[EG_LOG_MESSAGE_CAPACITY - 1] = L'\0';
        g_recent_head = (g_recent_head + 1) % EG_LOG_RECENT_CAPACITY;
        if (g_recent_count < EG_LOG_RECENT_CAPACITY) {
            ++g_recent_count;
        }
    }
    if (g_initialized && EnsureLogFileLocked(&now)) {
        char utf8[kMaxLineLength * 2] = {};
        const int byte_count = WideCharToMultiByte(CP_UTF8, 0, line, -1,
                                                   utf8, (int)sizeof(utf8), nullptr, nullptr);
        if (byte_count > 1) {
            LARGE_INTEGER fileSize = {};
            if (GetFileSizeEx(g_file, &fileSize) &&
                fileSize.QuadPart + (byte_count - 1) > g_max_log_bytes) {
                RotateLogFileLocked(&now);
            }
            if (g_file != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                (void)WriteFile(g_file, utf8, (DWORD)(byte_count - 1), &written, nullptr);
            }
        }
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void Log_Win32Error(LogLevel level, const wchar_t* context, unsigned long error_code)
{
    wchar_t* message = nullptr;
    const DWORD flags = FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                        FORMAT_MESSAGE_IGNORE_INSERTS;
    const DWORD length = FormatMessageW(flags, nullptr, error_code,
                                        MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT),
                                        (LPWSTR)&message, 0, nullptr);
    if (length > 0 && message != nullptr) {
        TrimTrailingNewlines(message);
    }
    Log_Write(level, L"%ls failed (win32=%lu): %ls",
              context != nullptr ? context : L"Win32 call",
              error_code,
              (length > 0 && message != nullptr) ? message : L"unknown error");
    if (message != nullptr) {
        LocalFree(message);
    }
}

bool Log_SetMaxFileBytes(long long limit)
{
    if (limit < kMinMaxLogBytes || limit > kHardMaxLogBytes) {
        return false;
    }
    AcquireSRWLockExclusive(&g_lock);
    g_max_log_bytes = limit;
    ReleaseSRWLockExclusive(&g_lock);
    return true;
}

int Log_GetRecentEntries(LogRecentEntry* out, int max_count)
{
    if (out == nullptr || max_count <= 0) {
        return 0;
    }
    int total = 0;
    AcquireSRWLockShared(&g_lock);
    total = g_recent_count < max_count ? g_recent_count : max_count;
    int start = g_recent_head - total;
    if (start < 0) {
        start += EG_LOG_RECENT_CAPACITY;
    }
    for (int i = 0; i < total; ++i) {
        out[i] = g_recent[(start + i) % EG_LOG_RECENT_CAPACITY];
    }
    ReleaseSRWLockShared(&g_lock);
    return total;
}
