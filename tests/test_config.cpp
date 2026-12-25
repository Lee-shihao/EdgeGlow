#include "test_framework.h"

#include "config.h"
#include "logger/logger.h"
#include "test_helpers.h"

#include <windows.h>

namespace {

void ClearConfigFiles()
{
    DeleteDirectoryIfExists(ExeIniPath());
    DeleteFileIfExists(ExeIniPath());
    DeleteDirectoryIfExists(FallbackIniPath());
    DeleteFileIfExists(FallbackIniPath());
}

} // namespace

TEST_CASE(Config_DefaultsAndWriteAll)
{
    ClearConfigFiles();
    Config_Init();
    const EdgeGlowConfig* cfg = Config_Get();
    REQUIRE(cfg != nullptr);
    CHECK_EQ(cfg->sample_interval_sec, 5);
    CHECK_EQ(cfg->log_level, 2);
    CHECK_EQ(cfg->glow_color_rgb, 15239543);
    CHECK_EQ(cfg->min_width_px, 12);
    CHECK_EQ(cfg->max_width_px, 28);
    CHECK_EQ(cfg->max_alpha, 120);
    CHECK_TRUE(cfg->glow_motion);
    CHECK_FALSE(cfg->has_baseline);
    CHECK_NEAR(cfg->base_shoulder_width, 0.0f, 1e-6f);
    CHECK_NEAR(cfg->base_neck_dy, 0.0f, 1e-6f);
    const std::wstring exeIni = ExeIniPath();
    CHECK_WSTREQ(Config_GetIniPath(), exeIni.c_str());

    CHECK_TRUE(Config_WriteAll());
    const std::string bytes = ReadFileBytes(ExeIniPath());
    CHECK_SCONTAINS(bytes, "SampleIntervalSec=5");
    CHECK_SCONTAINS(bytes, "LogLevel=2");
    CHECK_SCONTAINS(bytes, "GlowColorRGB=15239543");
    CHECK_SCONTAINS(bytes, "MinWidthPx=12");
    CHECK_SCONTAINS(bytes, "MaxWidthPx=28");
    CHECK_SCONTAINS(bytes, "MaxAlpha=120");
    CHECK_SCONTAINS(bytes, "HasBaseline=0");

    // Also covers the has_baseline == true branch of Config_WriteAll.
    CHECK_TRUE(Config_WriteBaseline(0.21f, 0.11f, 1.0f));
    CHECK_TRUE(Config_WriteAll());
    CHECK_SCONTAINS(ReadFileBytes(ExeIniPath()), "HasBaseline=1");
}

TEST_CASE(Config_ClampsInjectedValues)
{
    ClearConfigFiles();
    const std::string ini =
        "[General]\n"
        "SampleIntervalSec=9999\n"
        "LogLevel=9\n"
        "[Overlay]\n"
        "GlowColorRGB=123\n"
        "MinWidthPx=50\n"
        "MaxWidthPx=10\n"
        "MaxAlpha=999\n"
        "[Calibration]\n"
        "HasBaseline=1\nGeometryVersion=2\n"
        "BaseShoulderWidth=0.25\n"
        "BaseNeckDy=0.15\n";
    REQUIRE(WriteFileText(ExeIniPath(), ini));
    Config_Init();

    const EdgeGlowConfig* cfg = Config_Get();
    CHECK_EQ(cfg->sample_interval_sec, 30);
    CHECK_EQ(cfg->log_level, 4);
    CHECK_EQ(cfg->glow_color_rgb, 123);
    CHECK_EQ(cfg->min_width_px, 50);
    CHECK_EQ(cfg->max_width_px, 50);
    CHECK_EQ(cfg->max_alpha, 255);
    CHECK_TRUE(cfg->has_baseline);
    CHECK_NEAR(cfg->base_shoulder_width, 0.25f, 1e-4f);
    CHECK_NEAR(cfg->base_neck_dy, 0.15f, 1e-4f);
}

TEST_CASE(Config_ClampsLowValuesAndParsesFloats)
{
    ClearConfigFiles();
    const std::string ini =
        "[General]\n"
        "SampleIntervalSec=0\n"
        "LogLevel=0\n"
        "[Overlay]\n"
        "MinWidthPx=0\n"
        "MaxWidthPx=0\n"
        "MaxAlpha=0\n"
        "[Calibration]\n"
        "HasBaseline=0\n"
        "BaseShoulderWidth=not-a-float\n"
        "BaseNeckDy=0.12345\n";
    REQUIRE(WriteFileText(ExeIniPath(), ini));
    Config_Init();

    const EdgeGlowConfig* cfg = Config_Get();
    CHECK_EQ(cfg->sample_interval_sec, 1);
    CHECK_EQ(cfg->log_level, 0);
    CHECK_EQ(cfg->min_width_px, 1);
    CHECK_EQ(cfg->max_width_px, 1);
    CHECK_EQ(cfg->max_alpha, 0);
    CHECK_FALSE(cfg->has_baseline);
    CHECK_NEAR(cfg->base_shoulder_width, 0.0f, 1e-6f);
    CHECK_NEAR(cfg->base_neck_dy, 0.12345f, 1e-4f);
}

TEST_CASE(Config_PrefersExeIniOverFallback)
{
    ClearConfigFiles();
    REQUIRE(WriteFileText(ExeIniPath(),
                          "[General]\nSampleIntervalSec=5\n"));
    REQUIRE(WriteFileText(FallbackIniPath(),
                          "[General]\nSampleIntervalSec=9\n"));
    Config_Init();

    const std::wstring exeIni = ExeIniPath();
    CHECK_WSTREQ(Config_GetIniPath(), exeIni.c_str());
    const EdgeGlowConfig* cfg = Config_Get();
    CHECK_EQ(cfg->sample_interval_sec, 5);
}

TEST_CASE(Config_UsesFallbackWhenExeIniMissing)
{
    ClearConfigFiles();
    REQUIRE(WriteFileText(FallbackIniPath(),
                          "[General]\nSampleIntervalSec=11\n"));
    Config_Init();

    const std::wstring fallbackIni = FallbackIniPath();
    CHECK_WSTREQ(Config_GetIniPath(), fallbackIni.c_str());
    const EdgeGlowConfig* cfg = Config_Get();
    CHECK_EQ(cfg->sample_interval_sec, 11);
}

TEST_CASE(Config_WriteBaselinePersistsAndReloads)
{
    ClearConfigFiles();
    Config_Init();
    CHECK_FALSE(Config_Get()->has_baseline);

    CHECK_TRUE(Config_WriteBaseline(0.23456f, 0.12345f, 1.0f));
    const EdgeGlowConfig* cfg = Config_Get();
    CHECK_TRUE(cfg->has_baseline);
    CHECK_NEAR(cfg->base_shoulder_width, 0.23456f, 1e-4f);
    CHECK_NEAR(cfg->base_neck_dy, 0.12345f, 1e-4f);

    const std::string bytes = ReadFileBytes(ExeIniPath());
    CHECK_SCONTAINS(bytes, "HasBaseline=1");
    CHECK_SCONTAINS(bytes, "BaseShoulderWidth=0.23456");
    CHECK_SCONTAINS(bytes, "BaseNeckDy=0.12345");
    (void)Log_GetCurrentFilePath();

    // Reload from disk to verify persistence.
    Config_Init();
    const EdgeGlowConfig* reloaded = Config_Get();
    CHECK_TRUE(reloaded->has_baseline);
    CHECK_NEAR(reloaded->base_shoulder_width, 0.23456f, 1e-4f);
    CHECK_NEAR(reloaded->base_neck_dy, 0.12345f, 1e-4f);
}

TEST_CASE(Config_SaveLogLevelClampsAndPersists)
{
    ClearConfigFiles();
    Config_Init();

    CHECK_TRUE(Config_SaveLogLevel(3));
    CHECK_EQ(Config_Get()->log_level, 3);
    CHECK_SCONTAINS(ReadFileBytes(ExeIniPath()), "LogLevel=3");

    CHECK_TRUE(Config_SaveLogLevel(99));
    CHECK_EQ(Config_Get()->log_level, 4);
    CHECK_SCONTAINS(ReadFileBytes(ExeIniPath()), "LogLevel=4");

    CHECK_TRUE(Config_SaveLogLevel(-5));
    CHECK_EQ(Config_Get()->log_level, 0);
    CHECK_SCONTAINS(ReadFileBytes(ExeIniPath()), "LogLevel=0");
}

TEST_CASE(Config_FallsBackWhenExeIniWriteFails)
{
    ClearConfigFiles();
    // Create a directory at the exe ini path so writing that path must fail.
    REQUIRE(CreateDirectoryW(ExeIniPath().c_str(), nullptr) != FALSE);

    Config_Init();
    CHECK_TRUE(Config_WriteBaseline(0.3f, 0.2f, 1.0f));
    const std::wstring fallbackIni = FallbackIniPath();
    CHECK_WSTREQ(Config_GetIniPath(), fallbackIni.c_str());
    CHECK_TRUE(FileExists(FallbackIniPath()));
    const std::string bytes = ReadFileBytes(FallbackIniPath());
    CHECK_SCONTAINS(bytes, "HasBaseline=1");
    CHECK_SCONTAINS(bytes, "BaseShoulderWidth=0.30000");
    CHECK_SCONTAINS(bytes, "BaseNeckDy=0.20000");
    CHECK_TRUE(Config_Get()->has_baseline);

    // Cleanup directory placeholder so later tests see a clean path.
    DeleteDirectoryIfExists(ExeIniPath());
}

TEST_CASE(Config_WriteBaselineFailsWhenBothPathsUnwritable)
{
    ClearConfigFiles();
    REQUIRE(CreateDirectoryW(ExeIniPath().c_str(), nullptr) != FALSE);
    REQUIRE(EnsureDirectory(FallbackIniPath()));

    Config_Init();
    const std::wstring exeIni = ExeIniPath();
    CHECK_FALSE(Config_WriteBaseline(0.3f, 0.2f, 1.0f));
    CHECK_FALSE(Config_Get()->has_baseline);
    CHECK_WSTREQ(Config_GetIniPath(), exeIni.c_str());
    CHECK_FALSE(Config_WriteAll());
    CHECK_FALSE(Config_SaveLogLevel(3));

    DeleteDirectoryIfExists(ExeIniPath());
    DeleteDirectoryIfExists(FallbackIniPath());
}

TEST_CASE(Config_WorksWithoutLoggerInitialized)
{
    ClearConfigFiles();
    Log_Shutdown();
    Config_Init();
    const std::wstring exeIni = ExeIniPath();
    CHECK_WSTREQ(Config_GetIniPath(), exeIni.c_str());
    CHECK_TRUE(Config_WriteBaseline(0.27f, 0.14f, 1.0f));
    CHECK_TRUE(FileExists(ExeIniPath()));
    Log_Init();
}

TEST_CASE(Config_FallbackPathFailureWhenAlreadyUsingFallback)
{
    ClearConfigFiles();
    REQUIRE(WriteFileText(FallbackIniPath(), "[General]\nSampleIntervalSec=12\n"));
    Config_Init();
    const std::wstring fallbackIni = FallbackIniPath();
    CHECK_WSTREQ(Config_GetIniPath(), fallbackIni.c_str());
    CHECK_EQ(Config_Get()->sample_interval_sec, 12);

    DeleteFileIfExists(fallbackIni);
    REQUIRE(CreateDirectoryW(fallbackIni.c_str(), nullptr) != FALSE);
    CHECK_FALSE(Config_WriteBaseline(0.3f, 0.2f, 1.0f));
    DeleteDirectoryIfExists(fallbackIni);
}

TEST_CASE(Config_WriteFailsWithoutLoggerFallback)
{
    ClearConfigFiles();
    REQUIRE(CreateDirectoryW(ExeIniPath().c_str(), nullptr) != FALSE);
    Log_Shutdown();
    Config_Init();
    CHECK_FALSE(Config_WriteBaseline(0.3f, 0.2f, 1.0f));
    Log_Init();
    DeleteDirectoryIfExists(ExeIniPath());
}

TEST_CASE(Config_WriteFailureAfterLoggerShutdown)
{
    ClearConfigFiles();
    Config_Init();
    Log_Shutdown();
    REQUIRE(CreateDirectoryW(ExeIniPath().c_str(), nullptr) != FALSE);
    REQUIRE(EnsureDirectory(FallbackIniPath()));
    CHECK_FALSE(Config_WriteBaseline(0.3f, 0.2f, 1.0f));
    Log_Init();
    DeleteDirectoryIfExists(ExeIniPath());
    DeleteDirectoryIfExists(FallbackIniPath());
}

TEST_CASE(Config_GlowPreferencesPersist)
{
    ClearConfigFiles();
    Config_Init();
    CHECK_TRUE(Config_SaveGlow(0x6BBDB4,false));
    CHECK_EQ(Config_Get()->glow_color_rgb,0x6BBDB4);
    CHECK_FALSE(Config_Get()->glow_motion);
    Config_Init();
    CHECK_EQ(Config_Get()->glow_color_rgb,0x6BBDB4);
    CHECK_FALSE(Config_Get()->glow_motion);
    CHECK_FALSE(Config_SaveGlow(-1,true));
    CHECK_FALSE(Config_SaveGlow(0x1000000,true));
    CHECK_FALSE(Config_Get()->glow_motion);
    CHECK_TRUE(Config_SaveGlow(0xE88977,true));
    Config_Init();
    CHECK_TRUE(Config_Get()->glow_motion);
    CHECK_EQ(Config_Get()->glow_color_rgb,0xE88977);
}

TEST_CASE(Config_RhythmDefaultsClampAndPersist)
{
    ClearConfigFiles();
    Config_Init();
    const EdgeGlowConfig* cfg = Config_Get();
    CHECK_EQ(cfg->work_duration_min, 50);
    CHECK_EQ(cfg->rest_duration_min, 10);

    CHECK_TRUE(Config_WriteAll());
    const std::string bytes = ReadFileBytes(ExeIniPath());
    CHECK_SCONTAINS(bytes, "WorkDurationMin=50");
    CHECK_SCONTAINS(bytes, "RestDurationMin=10");

    // 保存后立即生效并写盘，重载后保持。
    CHECK_TRUE(Config_SaveRhythm(45, 15));
    CHECK_EQ(Config_Get()->work_duration_min, 45);
    CHECK_EQ(Config_Get()->rest_duration_min, 15);
    CHECK_SCONTAINS(ReadFileBytes(ExeIniPath()), "WorkDurationMin=45");
    CHECK_SCONTAINS(ReadFileBytes(ExeIniPath()), "RestDurationMin=15");
    Config_Init();
    CHECK_EQ(Config_Get()->work_duration_min, 45);
    CHECK_EQ(Config_Get()->rest_duration_min, 15);

    // 越界值夹取到允许范围。
    CHECK_TRUE(Config_SaveRhythm(0, 0));
    CHECK_EQ(Config_Get()->work_duration_min, EG_RHYTHM_WORK_MIN_MIN);
    CHECK_EQ(Config_Get()->rest_duration_min, EG_RHYTHM_REST_MIN_MIN);
    CHECK_TRUE(Config_SaveRhythm(9999, 9999));
    CHECK_EQ(Config_Get()->work_duration_min, EG_RHYTHM_WORK_MAX_MIN);
    CHECK_EQ(Config_Get()->rest_duration_min, EG_RHYTHM_REST_MAX_MIN);
}
