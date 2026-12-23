#include "debug_dump.h"

#include "logger/logger.h"

#include <windows.h>

#include <stdio.h>
#include <string.h>
#include <stdatomic.h>

static int g_enabled = 0;
static unsigned int g_sequence = 0;
static wchar_t g_last_path[MAX_PATH] = L"";

static int IsEnabled(void)
{
    return atomic_load(&g_enabled) != 0;
}

void PresenceDump_SetLevel(int log_level)
{
    // LOG_LEVEL_DEBUG=1、LOG_LEVEL_TRACE=0 时启用留证。
    atomic_store(&g_enabled, log_level <= LOG_LEVEL_DEBUG ? 1 : 0);
}

int PresenceDump_Enabled(void)
{
    return IsEnabled();
}

static int EnsureDumpDirectory(wchar_t* out_dir, size_t capacity)
{
    const wchar_t* log_dir = Log_GetDirectory();
    if (log_dir == NULL || log_dir[0] == L'\0') {
        return 0;
    }
    if (swprintf(out_dir, capacity, L"%ls\\presence", log_dir) < 0) {
        return 0;
    }
    if (!Log_EnsureDirectory(out_dir)) {
        return 0;
    }
    return 1;
}

// PPM (RGB24) 写入：头部 "P6\n192 192\n255\n" + 原始像素。
// 选择 PPM 而非 PNG/JPEG 是为了零依赖，便于脚本批量分析。
const wchar_t* PresenceDump_SaveFrame(const uint8_t* rgb192)
{
    if (!IsEnabled() || rgb192 == NULL) {
        return NULL;
    }

    wchar_t dir[MAX_PATH];
    if (!EnsureDumpDirectory(dir, MAX_PATH)) {
        return NULL;
    }

    // 环形序号：1..EG_PRESENCE_DUMP_MAX_FILES，覆盖最旧的样本。
    g_sequence = (g_sequence % EG_PRESENCE_DUMP_MAX_FILES) + 1;
    wchar_t name[64];
    (void)swprintf(name, 64, L"sample-%04u.ppm", g_sequence);

    wchar_t path[MAX_PATH];
    if (swprintf(path, MAX_PATH, L"%ls\\%ls", dir, name) < 0) {
        return NULL;
    }

    char header[64];
    const int header_len = snprintf(header, sizeof(header), "P6\n192 192\n255\n");
    if (header_len <= 0) {
        return NULL;
    }

    HANDLE file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return NULL;
    }

    DWORD written = 0;
    const BOOL header_ok = WriteFile(file, header, (DWORD)header_len, &written, NULL);
    const BOOL pixels_ok =
        header_ok && WriteFile(file, rgb192, 192u * 192u * 3u, &written, NULL);
    CloseHandle(file);

    if (!header_ok || !pixels_ok) {
        (void)DeleteFileW(path);
        return NULL;
    }

    wcsncpy(g_last_path, path, MAX_PATH - 1);
    g_last_path[MAX_PATH - 1] = L'\0';

    LOG_DEBUG(L"Presence dump: %ls (seq=%u)", path, g_sequence);
    return g_last_path;
}

const wchar_t* PresenceDump_LastPath(void)
{
    return g_last_path;
}
