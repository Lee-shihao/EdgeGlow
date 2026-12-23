#include "work_stats.h"

#include "logger/logger.h"

#include <windows.h>

#include <math.h>
#include <string.h>

#define EG_STATS_FILE_NAME L"work-stats.bin"
#define EG_STATS_RECORD_SIZE 48u

static uint32_t Crc32(const unsigned char* data, size_t size)
{
    uint32_t crc = 0xffffffffu;
    for (size_t i = 0; i < size; ++i) {
        crc ^= data[i];
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static void PutUint32(unsigned char* dst, uint32_t value)
{
    dst[0] = (unsigned char)value;
    dst[1] = (unsigned char)(value >> 8);
    dst[2] = (unsigned char)(value >> 16);
    dst[3] = (unsigned char)(value >> 24);
}

static uint32_t GetUint32(const unsigned char* src)
{
    return (uint32_t)src[0] |
           ((uint32_t)src[1] << 8) |
           ((uint32_t)src[2] << 16) |
           ((uint32_t)src[3] << 24);
}

static void PutFloat(unsigned char* dst, float value)
{
    uint32_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    PutUint32(dst, bits);
}

static float GetFloat(const unsigned char* src)
{
    const uint32_t bits = GetUint32(src);
    float value = 0.0f;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static bool BuildPaths(wchar_t* finalPath, size_t finalCapacity,
                       wchar_t* tempPath, size_t tempCapacity)
{
    const wchar_t* dir = Log_GetBaseDirectory();
    if (dir == NULL || dir[0] == L'\0') {
        return false;
    }
    if (swprintf(finalPath, finalCapacity, L"%ls\\%ls", dir, EG_STATS_FILE_NAME) < 0) {
        return false;
    }
    const DWORD pid = GetCurrentProcessId();
    if (swprintf(tempPath, tempCapacity, L"%ls.tmp.%lu", finalPath,
                 (unsigned long)pid) < 0) {
        return false;
    }
    return Log_EnsureDirectory(dir) != FALSE;
}

uint32_t WorkStats_LocalDayKey(void)
{
    SYSTEMTIME now = {};
    GetLocalTime(&now);
    return (uint32_t)now.wYear * 10000u + (uint32_t)now.wMonth * 100u + (uint32_t)now.wDay;
}

void WorkStats_Init(WorkStats* stats)
{
    if (stats == NULL) {
        return;
    }
    memset(stats, 0, sizeof(*stats));
    stats->day_key = WorkStats_LocalDayKey();
    stats->version = EG_WORK_STATS_VERSION;
}

bool WorkStats_RollDay(WorkStats* stats, uint32_t today)
{
    if (stats == NULL || today == 0 || stats->day_key == today) {
        return false;
    }
    stats->day_key = today;
    stats->version = EG_WORK_STATS_VERSION;
    stats->work_sec = 0.0f;
    stats->rest_sec = 0.0f;
    stats->poor_posture_sec = 0.0f;
    stats->current_streak_sec = 0.0f;
    stats->longest_streak_sec = 0.0f;
    stats->unknown_sec = 0.0f;
    stats->last_score = 0.0f;
    stats->reminder_count = 0;
    stats->sample_count = 0;
    return true;
}

void WorkStats_OnSample(WorkStats* stats, float dt, PresenceState verdict,
                        bool poor_posture, float score, bool reminder_fired)
{
    if (stats == NULL || dt <= 0.0f || !isfinite(dt)) {
        return;
    }

    if (verdict == PRESENCE_ABSENT) {
        stats->rest_sec += dt;
        stats->current_streak_sec = 0.0f;
        stats->unknown_sec = 0.0f;
    } else if (verdict == PRESENCE_PRESENT) {
        stats->unknown_sec = 0.0f;
        stats->work_sec += dt;
        stats->current_streak_sec += dt;
        if (stats->current_streak_sec > stats->longest_streak_sec) {
            stats->longest_streak_sec = stats->current_streak_sec;
        }
        if (poor_posture) {
            stats->poor_posture_sec += dt;
        }
    } else {
        // UNKNOWN：既不计工作也不计休息；长时间不可观测则中断连续工作段，
        // 避免把摄像头故障区间统计成持续工作。
        stats->unknown_sec += dt;
        if (stats->unknown_sec >= EG_STREAK_UNKNOWN_BREAK_SEC) {
            stats->current_streak_sec = 0.0f;
        }
    }
    ++stats->sample_count;

    if (reminder_fired && stats->last_score < 100.0f) {
        ++stats->reminder_count;
    }
    stats->last_score = score;
}

void WorkStats_OnReset(WorkStats* stats)
{
    if (stats == NULL) {
        return;
    }
    stats->last_score = 0.0f;
    stats->current_streak_sec = 0.0f;
    stats->unknown_sec = 0.0f;
}

bool WorkStats_Load(WorkStats* stats)
{
    if (stats == NULL) {
        return false;
    }
    WorkStats_Init(stats);

    wchar_t finalPath[MAX_PATH] = {};
    wchar_t tempPath[MAX_PATH] = {};
    if (!BuildPaths(finalPath, MAX_PATH, tempPath, MAX_PATH)) {
        return false;
    }

    HANDLE file = CreateFileW(finalPath, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    unsigned char record[EG_STATS_RECORD_SIZE] = {};
    DWORD bytesRead = 0;
    const BOOL readOk = ReadFile(file, record, EG_STATS_RECORD_SIZE, &bytesRead, NULL);
    CloseHandle(file);
    if (!readOk || bytesRead != EG_STATS_RECORD_SIZE) {
        return false;
    }
    if (GetUint32(record) != EG_WORK_STATS_VERSION ||
        GetUint32(record + EG_STATS_RECORD_SIZE - 4) != Crc32(record, EG_STATS_RECORD_SIZE - 4u)) {
        return false;
    }

    const uint32_t dayKey = GetUint32(record + 4);
    if (dayKey == 0) {
        return false;
    }
    const float work = GetFloat(record + 8);
    const float rest = GetFloat(record + 12);
    const float poor = GetFloat(record + 16);
    const float streak = GetFloat(record + 20);
    const float longest = GetFloat(record + 24);
    const float lastScore = GetFloat(record + 28);
    const uint32_t reminders = GetUint32(record + 32);
    const uint32_t samples = GetUint32(record + 36);
    if (!isfinite(work) || work < 0.0f || work > 86400.0f ||
        !isfinite(rest) || rest < 0.0f || rest > 86400.0f ||
        !isfinite(poor) || poor < 0.0f || poor > 86400.0f ||
        !isfinite(streak) || streak < 0.0f || streak > 86400.0f ||
        !isfinite(longest) || longest < 0.0f || longest > 86400.0f ||
        !isfinite(lastScore) || lastScore < 0.0f || lastScore > 10000.0f) {
        return false;
    }

    stats->day_key = dayKey;
    stats->work_sec = work;
    stats->rest_sec = rest;
    stats->poor_posture_sec = poor;
    stats->current_streak_sec = streak;
    stats->longest_streak_sec = longest;
    stats->unknown_sec = 0.0f;
    stats->last_score = lastScore;
    stats->reminder_count = reminders;
    stats->sample_count = samples;
    return true;
}

bool WorkStats_Save(const WorkStats* stats)
{
    if (stats == NULL) {
        return false;
    }
    wchar_t finalPath[MAX_PATH] = {};
    wchar_t tempPath[MAX_PATH] = {};
    if (!BuildPaths(finalPath, MAX_PATH, tempPath, MAX_PATH)) {
        return false;
    }

    unsigned char record[EG_STATS_RECORD_SIZE] = {};
    PutUint32(record, EG_WORK_STATS_VERSION);
    PutUint32(record + 4, stats->day_key);
    PutFloat(record + 8, stats->work_sec);
    PutFloat(record + 12, stats->rest_sec);
    PutFloat(record + 16, stats->poor_posture_sec);
    PutFloat(record + 20, stats->current_streak_sec);
    PutFloat(record + 24, stats->longest_streak_sec);
    PutFloat(record + 28, stats->last_score);
    PutUint32(record + 32, stats->reminder_count);
    PutUint32(record + 36, stats->sample_count);
    PutUint32(record + EG_STATS_RECORD_SIZE - 4, Crc32(record, EG_STATS_RECORD_SIZE - 4u));

    HANDLE file = CreateFileW(tempPath, GENERIC_WRITE, 0, NULL,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const BOOL writeOk = WriteFile(file, record, EG_STATS_RECORD_SIZE, &written, NULL);
    const BOOL flushOk = writeOk && FlushFileBuffers(file);
    CloseHandle(file);
    if (!writeOk || !flushOk || written != EG_STATS_RECORD_SIZE) {
        DeleteFileW(tempPath);
        return false;
    }
    if (!MoveFileExW(tempPath, finalPath,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath);
        return false;
    }
    return true;
}
