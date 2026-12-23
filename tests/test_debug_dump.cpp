#include "test_framework.h"

#include "debug_dump.h"
#include "logger/logger.h"
#include "test_helpers.h"

#include <windows.h>

#include <string>
#include <vector>

namespace {

std::wstring DumpDirectory()
{
    return std::wstring(Log_GetDirectory()) + L"\\presence";
}

std::vector<unsigned char> SolidFrame(unsigned char r, unsigned char g, unsigned char b)
{
    std::vector<unsigned char> frame(192u * 192u * 3u);
    for (size_t i = 0; i < frame.size(); i += 3) {
        frame[i] = r;
        frame[i + 1] = g;
        frame[i + 2] = b;
    }
    return frame;
}

} // namespace

TEST_CASE(PresenceDump_DisabledAtInfoLevel)
{
    Log_Init();
    PresenceDump_SetLevel((int)LOG_LEVEL_INFO);
    CHECK_EQ(PresenceDump_Enabled(), 0);

    const auto frame = SolidFrame(10, 20, 30);
    CHECK_TRUE(PresenceDump_SaveFrame(frame.data()) == nullptr);
    CHECK_FALSE(DirectoryExists(DumpDirectory()));

    PresenceDump_SetLevel((int)LOG_LEVEL_DEBUG);
    CHECK_EQ(PresenceDump_Enabled(), 1);
    PresenceDump_SetLevel((int)LOG_LEVEL_TRACE);
    CHECK_EQ(PresenceDump_Enabled(), 1);
    PresenceDump_SetLevel((int)LOG_LEVEL_INFO);
}

TEST_CASE(PresenceDump_WritesPpmWithHeaderAndPixels)
{
    Log_Init();
    PresenceDump_SetLevel((int)LOG_LEVEL_DEBUG);
    DeleteDirectoryIfExists(DumpDirectory());

    const auto frame = SolidFrame(1, 2, 3);
    const wchar_t* path = PresenceDump_SaveFrame(frame.data());
    CHECK_TRUE(path != nullptr);
    CHECK_TRUE(FileExists(path));
    CHECK_TRUE(DirectoryExists(DumpDirectory()));

    const std::string bytes = ReadFileBytes(path);
    const std::string header = "P6\n192 192\n255\n";
    CHECK_TRUE(bytes.size() == header.size() + frame.size());
    CHECK_TRUE(bytes.compare(0, header.size(), header) == 0);
    CHECK_EQ((int)(unsigned char)bytes[header.size() + 0], 1);
    CHECK_EQ((int)(unsigned char)bytes[header.size() + 1], 2);
    CHECK_EQ((int)(unsigned char)bytes[header.size() + 2], 3);

    CHECK_WSTREQ(PresenceDump_LastPath(), path);
    DeleteFileIfExists(path);
    PresenceDump_SetLevel((int)LOG_LEVEL_INFO);
}

TEST_CASE(PresenceDump_NullFrameIgnored)
{
    Log_Init();
    PresenceDump_SetLevel((int)LOG_LEVEL_DEBUG);
    DeleteDirectoryIfExists(DumpDirectory());

    CHECK_TRUE(PresenceDump_SaveFrame(nullptr) == nullptr);
    CHECK_FALSE(DirectoryExists(DumpDirectory()));
    PresenceDump_SetLevel((int)LOG_LEVEL_INFO);
}
