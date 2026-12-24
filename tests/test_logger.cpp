#include "test_framework.h"

#include "logger/logger.h"
#include "test_helpers.h"

#include <windows.h>

#include <cwchar>
#include <string>

namespace {

std::wstring AppendPath(const std::wstring& left, const std::wstring& right)
{
    if (left.empty()) {
        return right;
    }
    if (left.back() == L'\\' || left.back() == L'/') {
        return left + right;
    }
    return left + L"\\" + right;
}

} // namespace

TEST_CASE(Logger_InitPathsAndEnsureDirectory)
{
    Log_Init();
    const std::wstring expectedBase = AppendPath(TestAppDataDirectory(), L"EdgeGlow");
    const std::wstring expectedLogs = AppendPath(expectedBase, L"logs");
    CHECK_WSTREQ(Log_GetBaseDirectory(), expectedBase.c_str());
    CHECK_WSTREQ(Log_GetDirectory(), expectedLogs.c_str());
    CHECK_TRUE(DirectoryExists(expectedLogs));

    const std::wstring nested = AppendPath(TestTempDirectory(), L"nested\\a\\b");
    CHECK_TRUE(Log_EnsureDirectory(nested.c_str()));
    CHECK_TRUE(DirectoryExists(nested));
    CHECK_TRUE(Log_EnsureDirectory(expectedLogs.c_str()));
    CHECK_FALSE(Log_EnsureDirectory(nullptr));
    CHECK_FALSE(Log_EnsureDirectory(L""));
    const std::wstring tooLong(300, L'a');
    CHECK_FALSE(Log_EnsureDirectory(tooLong.c_str()));
}

TEST_CASE(Logger_LevelFilteringAndFileOutput)
{
    Log_Init();
    CHECK_WSTREQ(Log_GetLevelName(), L"INFO");

    Log_SetLevel(LOG_LEVEL_TRACE);
    CHECK_EQ((int)Log_GetLevel(), (int)LOG_LEVEL_TRACE);
    CHECK_WSTREQ(Log_GetLevelName(), L"TRACE");
    Log_SetLevel(LOG_LEVEL_DEBUG);
    CHECK_WSTREQ(Log_GetLevelName(), L"DEBUG");
    Log_SetLevel(LOG_LEVEL_INFO);
    CHECK_WSTREQ(Log_GetLevelName(), L"INFO");
    Log_SetLevel(LOG_LEVEL_WARN);
    CHECK_WSTREQ(Log_GetLevelName(), L"WARN");
    Log_SetLevel(LOG_LEVEL_ERROR);
    CHECK_WSTREQ(Log_GetLevelName(), L"ERROR");
    CHECK_EQ((int)Log_GetLevel(), (int)LOG_LEVEL_ERROR);

    Log_SetLevel(LOG_LEVEL_WARN);
    Log_Write(LOG_LEVEL_INFO, L"filtered-marker-info-401");
    CHECK_TRUE(Log_GetCurrentFilePath()[0] == L'\0');

    Log_Write(LOG_LEVEL_WARN, L"visible-warn-marker-402 number=%d", 402);
    const std::wstring logPath = Log_GetCurrentFilePath();
    REQUIRE(!logPath.empty());
    CHECK_TRUE(FileExists(logPath));

    std::wstring content = ReadFileUtf8Wide(logPath);
    CHECK_WSCONTAINS(content.c_str(), L"visible-warn-marker-402 number=402");
    CHECK_WSCONTAINS(content.c_str(), L"[WARN]");
    CHECK_TRUE(wcsstr(content.c_str(), L"filtered-marker-info-401") == nullptr);
    CHECK_SCONTAINS(ReadFileBytes(logPath), "\r\n");

    LogRecentEntry entries[4] = {};
    const int count = Log_GetRecentEntries(entries, 4);
    REQUIRE(count >= 1);
    CHECK_EQ(entries[count - 1].level, (int)LOG_LEVEL_WARN);
    CHECK_WSCONTAINS(entries[count - 1].message, L"visible-warn-marker-402");

    // Lowering the threshold enables DEBUG output.
    Log_SetLevel(LOG_LEVEL_DEBUG);
    Log_Write(LOG_LEVEL_DEBUG, L"debug-marker-403");
    content = ReadFileUtf8Wide(logPath);
    CHECK_WSCONTAINS(content.c_str(), L"debug-marker-403");
    CHECK_WSCONTAINS(content.c_str(), L"[DEBUG]");
    Log_Write(LOG_LEVEL_INFO, nullptr);
    Log_SetLevel(LOG_LEVEL_INFO);
}

TEST_CASE(Logger_RecentRingOrderingAndCapacity)
{
    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);

    for (int i = 0; i < 20; ++i) {
        Log_Write(LOG_LEVEL_INFO, L"ring-msg-%02d", i);
    }

    LogRecentEntry entries[20] = {};
    CHECK_EQ(Log_GetRecentEntries(entries, 16), 16);
    CHECK_WSTREQ(entries[0].message, L"ring-msg-04");
    CHECK_WSTREQ(entries[15].message, L"ring-msg-19");
    CHECK_EQ(entries[0].level, (int)LOG_LEVEL_INFO);
    CHECK_TRUE(entries[0].hour < 24);
    CHECK_TRUE(entries[0].minute < 60);
    CHECK_TRUE(entries[0].second < 60);

    CHECK_EQ(Log_GetRecentEntries(entries, 4), 4);
    CHECK_WSTREQ(entries[0].message, L"ring-msg-16");
    CHECK_WSTREQ(entries[3].message, L"ring-msg-19");

    CHECK_EQ(Log_GetRecentEntries(entries, 100), 16);
    CHECK_WSTREQ(entries[0].message, L"ring-msg-04");
    CHECK_EQ(Log_GetRecentEntries(entries, 0), 0);
    CHECK_EQ(Log_GetRecentEntries(nullptr, 4), 0);
    CHECK_EQ(Log_GetRecentEntries(entries, -1), 0);

    // Re-initialization resets the recent ring.
    Log_Init();
    CHECK_EQ(Log_GetRecentEntries(entries, 16), 0);
    CHECK_WSTREQ(Log_GetCurrentFilePath(), L"");
}

TEST_CASE(Logger_Win32ErrorMessage)
{
    Log_Init();
    Log_SetLevel(LOG_LEVEL_WARN);

    Log_Win32Error(LOG_LEVEL_WARN, L"TestContextAlpha", 2);
    LogRecentEntry entry = {};
    CHECK_EQ(Log_GetRecentEntries(&entry, 1), 1);
    CHECK_EQ(entry.level, (int)LOG_LEVEL_WARN);
    CHECK_WSCONTAINS(entry.message, L"TestContextAlpha");
    CHECK_WSCONTAINS(entry.message, L"win32=2");

    Log_Win32Error(LOG_LEVEL_ERROR, nullptr, 999999);
    CHECK_EQ(Log_GetRecentEntries(&entry, 1), 1);
    CHECK_EQ(entry.level, (int)LOG_LEVEL_ERROR);
    CHECK_WSCONTAINS(entry.message, L"Win32 call");
    CHECK_WSCONTAINS(entry.message, L"unknown error");

    Log_SetLevel(LOG_LEVEL_INFO);
}

TEST_CASE(Logger_InvalidLevelNameFallsBackToInfo)
{
    Log_Init();
    Log_SetLevel(static_cast<LogLevel>(99));
    CHECK_WSTREQ(Log_GetLevelName(), L"INFO");
    // Error (4) is below the configured 99, so the entry is filtered out.
    Log_Write(LOG_LEVEL_ERROR, L"invalid-level-filtered-701");
    LogRecentEntry entry = {};
    CHECK_EQ(Log_GetRecentEntries(&entry, 1), 0);
    Log_SetLevel(LOG_LEVEL_INFO);
    Log_Init();
}

TEST_CASE(Logger_FallsBackToTempWhenLocalAppDataMissing)
{
    wchar_t original[MAX_PATH] = {};
    const DWORD originalLength = GetEnvironmentVariableW(L"LOCALAPPDATA", original, MAX_PATH);
    const bool hadOriginal = originalLength > 0 && originalLength < MAX_PATH;

    SetEnvironmentVariableW(L"LOCALAPPDATA", nullptr);
    Log_Init();

    wchar_t tempPath[MAX_PATH] = {};
    const DWORD tempLength = GetTempPathW(MAX_PATH, tempPath);
    REQUIRE(tempLength > 0 && tempLength < MAX_PATH);
    std::wstring expected(tempPath);
    while (!expected.empty() &&
           (expected.back() == L'\\' || expected.back() == L'/')) {
        expected.pop_back();
    }
    expected += L"\\EdgeGlow";
    const std::wstring expectedLogs = expected + L"\\logs";

    CHECK_WSTREQ(Log_GetBaseDirectory(), expected.c_str());
    CHECK_TRUE(DirectoryExists(expectedLogs));

    if (hadOriginal) {
        SetEnvironmentVariableW(L"LOCALAPPDATA", original);
    } else {
        SetEnvironmentVariableW(L"LOCALAPPDATA", TestAppDataDirectory().c_str());
    }
    Log_Init();
    RemoveTree(expected);
    SetEnvironmentVariableW(L"LOCALAPPDATA", TestAppDataDirectory().c_str());
    Log_Init();
}

TEST_CASE(Logger_LogFileOpenFailureIsHandled)
{
    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);
    const std::wstring logs = Log_GetDirectory();

    // Replace the log directory with a regular file so log creation must fail.
    REQUIRE(RemoveTree(logs));
    REQUIRE(WriteFileText(logs, "blocker"));

    Log_Write(LOG_LEVEL_INFO, L"blocked-log-dir-marker-801");
    LogRecentEntry entry = {};
    CHECK_EQ(Log_GetRecentEntries(&entry, 1), 1);
    CHECK_WSCONTAINS(entry.message, L"blocked-log-dir-marker-801");
    CHECK_FALSE(FileExists(Log_GetCurrentFilePath()));

    DeleteFileIfExists(logs);
    Log_Init();
    CHECK_TRUE(DirectoryExists(logs));
}

TEST_CASE(Logger_RotatesWhenFileExceedsLimit)
{
    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);
    CHECK_FALSE(Log_SetMaxFileBytes(100));
    CHECK_FALSE(Log_SetMaxFileBytes(100LL * 1024 * 1024));
    CHECK_TRUE(Log_SetMaxFileBytes(4096));

    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);
    Log_Write(LOG_LEVEL_INFO, L"rotate-init");
    const std::wstring logPath = Log_GetCurrentFilePath();
    REQUIRE(!logPath.empty());
    const std::wstring backupPath = logPath + L".1";
    DeleteFileIfExists(logPath);
    DeleteFileIfExists(backupPath);
    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);

    // 写入足够多的日志以触发轮转（每行约 120 字节）。
    for (int i = 0; i < 80; ++i) {
        Log_Write(LOG_LEVEL_INFO, L"rotate-marker-%03d payload-abcdefghijklmnopqrstuvwxyz", i);
    }
    CHECK_TRUE(FileExists(backupPath));
    CHECK_TRUE(FileExists(logPath));
    CHECK_TRUE(ReadFileBytes(logPath).size() <= 4096);
    CHECK_TRUE(ReadFileBytes(backupPath).size() > 0);
    CHECK_SCONTAINS(ReadFileBytes(backupPath), "rotate-marker-");

    Log_SetMaxFileBytes(8LL * 1024 * 1024);
    DeleteFileIfExists(backupPath);
    Log_Init();
}

TEST_CASE(Logger_WriteAfterShutdownDoesNotCreateFile)
{
    Log_Shutdown();
    Log_SetLevel(LOG_LEVEL_INFO);
    Log_Write(LOG_LEVEL_INFO, L"after-shutdown-marker-901");
    LogRecentEntry entry = {};
    CHECK_EQ(Log_GetRecentEntries(&entry, 1), 1);
    CHECK_WSCONTAINS(entry.message, L"after-shutdown-marker-901");
    CHECK_WSTREQ(Log_GetDirectory(), L"");
    Log_Init();
    CHECK_TRUE(DirectoryExists(Log_GetDirectory()));
}

TEST_CASE(Logger_LongMessageRetainsTail)
{
    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);
    std::wstring message(850,L'x');
    message+=L" visible-tail-12345";
    Log_Write(LOG_LEVEL_INFO,L"%ls",message.c_str());
    LogRecentEntry entry={};
    REQUIRE(Log_GetRecentEntries(&entry,1)==1);
    CHECK_WSTREQ(entry.message,message.c_str());
    CHECK_WSCONTAINS(entry.message,L"visible-tail-12345");
}
