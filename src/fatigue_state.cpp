#include "fatigue_state.h"

#include "fatigue_fsm.h"
#include "logger/logger.h"

#include <windows.h>

#include <cmath>
#include <cstring>
#include <cstdio>

namespace {

const uint32_t kMagic = 0x53544445u;
const uint32_t kVersion = 1u;
const DWORD kRecordSize = 28u;

void PutUint32(unsigned char* dst, uint32_t value)
{
    dst[0] = static_cast<unsigned char>(value);
    dst[1] = static_cast<unsigned char>(value >> 8);
    dst[2] = static_cast<unsigned char>(value >> 16);
    dst[3] = static_cast<unsigned char>(value >> 24);
}

void PutUint64(unsigned char* dst, uint64_t value)
{
    for (int i = 0; i < 8; ++i) {
        dst[i] = static_cast<unsigned char>(value >> (i * 8));
    }
}

uint32_t GetUint32(const unsigned char* src)
{
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

uint64_t GetUint64(const unsigned char* src)
{
    uint64_t value = 0;
    for (int i = 0; i < 8; ++i) {
        value |= static_cast<uint64_t>(src[i]) << (i * 8);
    }
    return value;
}

uint32_t Crc32(const unsigned char* data, size_t size)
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

const wchar_t* StateDirectory()
{
    return Log_GetBaseDirectory();
}

bool BuildStatePaths(wchar_t* finalPath, size_t finalCapacity,
                    wchar_t* tempPath, size_t tempCapacity)
{
    const wchar_t* dir = StateDirectory();
    if (dir == nullptr || dir[0] == L'\0') {
        return false;
    }
    if (swprintf(finalPath, finalCapacity, L"%ls\\fatigue-state.bin", dir) < 0) {
        return false;
    }
    const DWORD pid = GetCurrentProcessId();
    if (swprintf(tempPath, tempCapacity, L"%ls.tmp.%lu", finalPath, pid) < 0) {
        return false;
    }
    return Log_EnsureDirectory(dir);
}

} // namespace

uint64_t FatigueState_NowUnixMs()
{
    FILETIME fileTime = {};
    GetSystemTimeAsFileTime(&fileTime);
    const uint64_t ticks = (static_cast<uint64_t>(fileTime.dwHighDateTime) << 32) |
                           static_cast<uint64_t>(fileTime.dwLowDateTime);
    const uint64_t epochTicks = 116444736000000000ULL;
    return ticks >= epochTicks ? (ticks - epochTicks) / 10000ULL : 0;
}

float FatigueState_ApplyOfflineDecay(float score, uint64_t saved_at_ms,
                                     uint64_t now_ms, float rest_duration_sec)
{
    if (!std::isfinite(score) || score <= 0.0f) {
        return 0.0f;
    }
    if (saved_at_ms == 0 || now_ms <= saved_at_ms) {
        return score;
    }
    const float rest = rest_duration_sec > 1.0f
                           ? rest_duration_sec
                           : static_cast<float>(EG_REST_DURATION_SEC);
    const double downtimeSec =
        static_cast<double>(now_ms - saved_at_ms) / 1000.0;
    if (downtimeSec >= rest) return 0.0f;
    const double recovered =
        static_cast<double>(score) - 100.0 * downtimeSec / static_cast<double>(rest);
    if (!std::isfinite(recovered) || recovered <= 0.0) {
        return 0.0f;
    }
    return static_cast<float>(recovered);
}

bool FatigueState_Load(FatigueState* out)
{
    if (out == nullptr) {
        return false;
    }
    out->fatigue_score = 0.0f;
    out->saved_at_unix_ms = 0;

    wchar_t finalPath[MAX_PATH] = {};
    wchar_t tempPath[MAX_PATH] = {};
    if (!BuildStatePaths(finalPath, MAX_PATH, tempPath, MAX_PATH)) {
        return false;
    }

    HANDLE file = CreateFileW(finalPath, GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }

    unsigned char record[kRecordSize] = {};
    DWORD bytesRead = 0;
    const BOOL readOk = ReadFile(file, record, kRecordSize, &bytesRead, nullptr);
    CloseHandle(file);
    if (!readOk || bytesRead != kRecordSize) {
        return false;
    }

    if (GetUint32(record) != kMagic ||
        GetUint32(record + 4) != kVersion ||
        GetUint32(record + 8) != 0u ||
        GetUint32(record + 24) != Crc32(record, 24u)) {
        return false;
    }

    uint32_t scoreBits = GetUint32(record + 12);
    float score = 0.0f;
    memcpy(&score, &scoreBits, sizeof(score));
    const uint64_t savedAt = GetUint64(record + 16);
    if (!std::isfinite(score) || score < 0.0f || score > 10000.0f ||
        savedAt == 0) {
        return false;
    }

    out->fatigue_score = score;
    out->saved_at_unix_ms = savedAt;
    return true;
}

bool FatigueState_SaveAt(float score, uint64_t saved_at_ms)
{
    if (!std::isfinite(score) || score < 0.0f || score > 10000.0f ||
        saved_at_ms == 0) {
        LOG_WARN(L"Fatigue state save rejected invalid values");
        return false;
    }

    wchar_t finalPath[MAX_PATH] = {};
    wchar_t tempPath[MAX_PATH] = {};
    if (!BuildStatePaths(finalPath, MAX_PATH, tempPath, MAX_PATH)) {
        LOG_WARN(L"Fatigue state directory unavailable");
        return false;
    }

    unsigned char record[kRecordSize] = {};
    PutUint32(record, kMagic);
    PutUint32(record + 4, kVersion);
    PutUint32(record + 8, 0u);
    uint32_t scoreBits = 0;
    memcpy(&scoreBits, &score, sizeof(score));
    PutUint32(record + 12, scoreBits);
    PutUint64(record + 16, saved_at_ms);
    PutUint32(record + 24, Crc32(record, 24u));

    HANDLE file = CreateFileW(tempPath, GENERIC_WRITE,
                              0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        Log_Win32Error(LOG_LEVEL_WARN, L"Fatigue state temp create failed",
                       GetLastError());
        return false;
    }

    DWORD bytesWritten = 0;
    const BOOL writeOk = WriteFile(file, record, kRecordSize,
                                   &bytesWritten, nullptr);
    const BOOL flushOk = writeOk && FlushFileBuffers(file);
    CloseHandle(file);
    if (!writeOk || !flushOk || bytesWritten != kRecordSize) {
        DeleteFileW(tempPath);
        Log_Win32Error(LOG_LEVEL_WARN, L"Fatigue state temp write failed",
                       GetLastError());
        return false;
    }

    if (!MoveFileExW(tempPath, finalPath,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath);
        Log_Win32Error(LOG_LEVEL_WARN, L"Fatigue state replace failed",
                       GetLastError());
        return false;
    }
    return true;
}

bool FatigueState_Save(float score)
{
    return FatigueState_SaveAt(score, FatigueState_NowUnixMs());
}
