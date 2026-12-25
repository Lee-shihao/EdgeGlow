#include "config.h"

#include "logger/logger.h"
#include "posture.h"
#include <math.h>

#include <stdlib.h>
#include <wchar.h>
#include <windows.h>

#define EG_SECTION_GENERAL      L"General"
#define EG_SECTION_OVERLAY      L"Overlay"
#define EG_SECTION_CALIBRATION  L"Calibration"

static wchar_t s_ini_path[MAX_PATH] = L"edgeglow.ini";
static wchar_t s_fallback_path[MAX_PATH] = L"";
static EdgeGlowConfig s_config;

static int clamp_int(int value, int low, int high)
{
    if (value < low) {
        return low;
    }
    if (value > high) {
        return high;
    }
    return value;
}

static void copy_wide(wchar_t* destination, size_t capacity, const wchar_t* source)
{
    wcsncpy(destination, source, capacity - 1);
    destination[capacity - 1] = L'\0';
}

static bool write_with_fallback(bool is_section, const wchar_t* section,
                                const wchar_t* key, const wchar_t* value)
{
    const BOOL result = is_section
                            ? WritePrivateProfileSectionW(section, value, s_ini_path)
                            : WritePrivateProfileStringW(section, key, value, s_ini_path);
    if (result) {
        return true;
    }

    const DWORD first_error = GetLastError();
    Log_Win32Error(LOG_LEVEL_WARN, L"Config write failed", first_error);

    if (s_fallback_path[0] != L'\0' && wcscmp(s_ini_path, s_fallback_path) != 0) {
        const wchar_t* base_dir = Log_GetBaseDirectory();
        if (base_dir[0] != L'\0') {
            (void)Log_EnsureDirectory(base_dir);
        }
        const BOOL fallback_result =
            is_section
                ? WritePrivateProfileSectionW(section, value, s_fallback_path)
                : WritePrivateProfileStringW(section, key, value, s_fallback_path);
        if (fallback_result) {
            copy_wide(s_ini_path, MAX_PATH, s_fallback_path);
            LOG_WARN(L"Config write fell back to %ls", s_fallback_path);
            return true;
        }
        Log_Win32Error(LOG_LEVEL_ERROR, L"Config write fallback failed", GetLastError());
    }
    return false;
}

static bool write_string(const wchar_t* section, const wchar_t* key, const wchar_t* value)
{
    return write_with_fallback(false, section, key, value);
}

static bool write_section(const wchar_t* section, const wchar_t* content)
{
    return write_with_fallback(true, section, NULL, content);
}

static bool write_int(const wchar_t* section, const wchar_t* key, int value)
{
    wchar_t buffer[32];
    (void)swprintf(buffer, 32, L"%d", value);
    return write_string(section, key, buffer);
}

static bool write_float(const wchar_t* section, const wchar_t* key, float value)
{
    wchar_t buffer[64];
    (void)swprintf(buffer, 64, L"%.5f", value);
    return write_string(section, key, buffer);
}

static float read_float(const wchar_t* section, const wchar_t* key,
                        const wchar_t* default_text, float fallback)
{
    wchar_t buffer[64];
    wchar_t* end = NULL;
    float value;

    (void)GetPrivateProfileStringW(section, key, default_text,
                                   buffer, 64, s_ini_path);
    value = wcstof(buffer, &end);
    if (end == buffer || !isfinite(value)) {
        return fallback;
    }
    return value;
}

void Config_Init(void)
{
    wchar_t module_path[MAX_PATH];
    wchar_t exe_ini[MAX_PATH] = L"edgeglow.ini";
    DWORD length = GetModuleFileNameW(NULL, module_path, MAX_PATH);

    if (length > 0 && length < MAX_PATH) {
        wchar_t* slash = wcsrchr(module_path, L'\\');
        if (slash != NULL) {
            slash[1] = L'\0';
            (void)swprintf(exe_ini, MAX_PATH, L"%lsedgeglow.ini", module_path);
        }
    }

    s_fallback_path[0] = L'\0';
    const wchar_t* base_dir = Log_GetBaseDirectory();
    if (base_dir[0] != L'\0') {
        (void)swprintf(s_fallback_path, MAX_PATH, L"%ls\\edgeglow.ini", base_dir);
    }

    /* 优先使用 exe 同级配置（兼容旧版本）；若仅回退位置存在则使用回退位置。 */
    if (s_fallback_path[0] != L'\0' &&
        GetFileAttributesW(s_fallback_path) != INVALID_FILE_ATTRIBUTES &&
        GetFileAttributesW(exe_ini) == INVALID_FILE_ATTRIBUTES) {
        copy_wide(s_ini_path, MAX_PATH, s_fallback_path);
    } else {
        copy_wide(s_ini_path, MAX_PATH, exe_ini);
    }

    s_config.sample_interval_sec = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_GENERAL, L"SampleIntervalSec", 5, s_ini_path),
        1, 30);
    s_config.log_level = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_GENERAL, L"LogLevel", 2, s_ini_path),
        0, 4);
    s_config.work_duration_min = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_GENERAL, L"WorkDurationMin",
                              EG_RHYTHM_WORK_DEFAULT_MIN, s_ini_path),
        EG_RHYTHM_WORK_MIN_MIN, EG_RHYTHM_WORK_MAX_MIN);
    s_config.rest_duration_min = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_GENERAL, L"RestDurationMin",
                              EG_RHYTHM_REST_DEFAULT_MIN, s_ini_path),
        EG_RHYTHM_REST_MIN_MIN, EG_RHYTHM_REST_MAX_MIN);

    s_config.glow_color_rgb = GetPrivateProfileIntW(
        EG_SECTION_OVERLAY, L"GlowColorRGB", 15239543, s_ini_path);
    s_config.min_width_px = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_OVERLAY, L"MinWidthPx", 12, s_ini_path),
        1, 200);
    s_config.max_width_px = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_OVERLAY, L"MaxWidthPx", 28, s_ini_path),
        1, 400);
    s_config.max_alpha = clamp_int(
        GetPrivateProfileIntW(EG_SECTION_OVERLAY, L"MaxAlpha", 120, s_ini_path),
        0, 255);
    s_config.glow_motion = GetPrivateProfileIntW(EG_SECTION_OVERLAY, L"Motion", 1, s_ini_path) != 0;
    s_config.auto_check_update = GetPrivateProfileIntW(
        EG_SECTION_GENERAL, L"AutoCheckUpdate", 0, s_ini_path) != 0;

    s_config.has_baseline = GetPrivateProfileIntW(
        EG_SECTION_CALIBRATION, L"HasBaseline", 0, s_ini_path) != 0;
    s_config.base_shoulder_width = read_float(
        EG_SECTION_CALIBRATION, L"BaseShoulderWidth", L"0.0", 0.0f);
    s_config.base_neck_dy = read_float(
        EG_SECTION_CALIBRATION, L"BaseNeckDy", L"0.0", 0.0f);
    s_config.base_aspect_ratio = read_float(
        EG_SECTION_CALIBRATION, L"AspectRatio", L"1.0", 1.0f);
    // v2 基准使用等比例坐标，旧版基准不能直接复用。
    s_config.has_baseline = s_config.has_baseline &&
        GetPrivateProfileIntW(EG_SECTION_CALIBRATION, L"GeometryVersion", 0, s_ini_path) == 2 &&
        Posture_BaselineValid(s_config.base_shoulder_width, s_config.base_neck_dy) &&
        s_config.base_aspect_ratio >= 0.25f && s_config.base_aspect_ratio <= 4.0f;

    if (s_config.max_width_px < s_config.min_width_px) {
        s_config.max_width_px = s_config.min_width_px;
    }

    LOG_INFO(L"Config loaded: ini=%ls sample=%d logLevel=%d rhythm=%d/%d baseline=%d",
             s_ini_path, s_config.sample_interval_sec, s_config.log_level,
             s_config.work_duration_min, s_config.rest_duration_min,
             s_config.has_baseline ? 1 : 0);
    if (s_config.sample_interval_sec < 3) {
        LOG_WARN(L"SampleIntervalSec=%d is a debugging setting; production default is 5s",
                 s_config.sample_interval_sec);
    }
}

const EdgeGlowConfig* Config_Get(void)
{
    return &s_config;
}

const wchar_t* Config_GetIniPath(void)
{
    return s_ini_path;
}

bool Config_WriteAll(void)
{
    bool ok = true;

    if (!write_int(EG_SECTION_GENERAL, L"SampleIntervalSec", s_config.sample_interval_sec)) ok = false;
    if (!write_int(EG_SECTION_GENERAL, L"LogLevel", s_config.log_level)) ok = false;
    if (!write_int(EG_SECTION_GENERAL, L"WorkDurationMin", s_config.work_duration_min)) ok = false;
    if (!write_int(EG_SECTION_GENERAL, L"RestDurationMin", s_config.rest_duration_min)) ok = false;
    if (!write_int(EG_SECTION_GENERAL, L"AutoCheckUpdate", s_config.auto_check_update ? 1 : 0)) ok = false;

    if (!write_int(EG_SECTION_OVERLAY, L"GlowColorRGB", s_config.glow_color_rgb)) ok = false;
    if (!write_int(EG_SECTION_OVERLAY, L"MinWidthPx", s_config.min_width_px)) ok = false;
    if (!write_int(EG_SECTION_OVERLAY, L"MaxWidthPx", s_config.max_width_px)) ok = false;
    if (!write_int(EG_SECTION_OVERLAY, L"MaxAlpha", s_config.max_alpha)) ok = false;
    if (!write_int(EG_SECTION_OVERLAY, L"Motion", s_config.glow_motion ? 1 : 0)) ok = false;

    if (!write_int(EG_SECTION_CALIBRATION, L"HasBaseline", s_config.has_baseline ? 1 : 0)) ok = false;
    if (!write_float(EG_SECTION_CALIBRATION, L"BaseShoulderWidth", s_config.base_shoulder_width)) ok = false;
    if (!write_float(EG_SECTION_CALIBRATION, L"BaseNeckDy", s_config.base_neck_dy)) ok = false;
    if (!write_float(EG_SECTION_CALIBRATION, L"AspectRatio", s_config.base_aspect_ratio)) ok = false;
    if (!write_int(EG_SECTION_CALIBRATION, L"GeometryVersion", 2)) ok = false;
    return ok;
}

bool Config_WriteBaseline(float shoulder_width, float neck_dy, float aspect_ratio)
{
    if (!Posture_BaselineValid(shoulder_width, neck_dy) || !isfinite(aspect_ratio) ||
        aspect_ratio < 0.25f || aspect_ratio > 4.0f) return false;
    wchar_t shoulder_text[64];
    wchar_t neck_text[64];
    wchar_t content[256];
    int pos = 0;

    (void)swprintf(shoulder_text, 64, L"%.5f", shoulder_width);
    (void)swprintf(neck_text, 64, L"%.5f", neck_dy);

    pos += swprintf(content + pos, 256 - pos, L"HasBaseline=1");
    content[pos++] = L'\0';
    pos += swprintf(content + pos, 256 - pos, L"BaseShoulderWidth=%ls", shoulder_text);
    content[pos++] = L'\0';
    pos += swprintf(content + pos, 256 - pos, L"BaseNeckDy=%ls", neck_text);
    content[pos++] = L'\0';
    pos += swprintf(content + pos, 256 - pos, L"AspectRatio=%.5f", aspect_ratio);
    content[pos++] = L'\0';
    pos += swprintf(content + pos, 256 - pos, L"GeometryVersion=2");
    content[pos++] = L'\0';
    content[pos] = L'\0';

    if (!write_section(EG_SECTION_CALIBRATION, content)) {
        return false;
    }

    s_config.has_baseline = true;
    s_config.base_shoulder_width = shoulder_width;
    s_config.base_neck_dy = neck_dy;
    s_config.base_aspect_ratio = aspect_ratio;
    return true;
}

bool Config_SaveLogLevel(int log_level)
{
    const int clamped = clamp_int(log_level, 0, 4);
    const bool ok = write_int(EG_SECTION_GENERAL, L"LogLevel", clamped);
    if (ok) {
        s_config.log_level = clamped;
    }
    return ok;
}

bool Config_SaveGlow(int color_rgb, bool motion)
{
    if (color_rgb < 0 || color_rgb > 0xffffff) return false;
    if (!write_int(EG_SECTION_OVERLAY, L"GlowColorRGB", color_rgb) ||
        !write_int(EG_SECTION_OVERLAY, L"Motion", motion ? 1 : 0)) return false;
    s_config.glow_color_rgb = color_rgb;
    s_config.glow_motion = motion;
    return true;
}

bool Config_SaveAutoCheckUpdate(bool enabled)
{
    if (!write_int(EG_SECTION_GENERAL, L"AutoCheckUpdate", enabled ? 1 : 0)) {
        return false;
    }
    s_config.auto_check_update = enabled;
    return true;
}

bool Config_SaveRhythm(int work_min, int rest_min)
{
    const int work = clamp_int(work_min, EG_RHYTHM_WORK_MIN_MIN, EG_RHYTHM_WORK_MAX_MIN);
    const int rest = clamp_int(rest_min, EG_RHYTHM_REST_MIN_MIN, EG_RHYTHM_REST_MAX_MIN);
    if (!write_int(EG_SECTION_GENERAL, L"WorkDurationMin", work) ||
        !write_int(EG_SECTION_GENERAL, L"RestDurationMin", rest)) {
        return false;
    }
    s_config.work_duration_min = work;
    s_config.rest_duration_min = rest;
    return true;
}
