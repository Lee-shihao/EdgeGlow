#include "test_framework.h"

#include "camera_mf.h"
#include "config.h"
#include "diagnostics.h"
#include "localization.h"
#include "logger/logger.h"
#include "shared_state.h"
#include "test_helpers.h"
#include "test_stubs.h"
#include "version.h"

#include <cwchar>
#include <cstdio>
#include <string>

namespace {

const wchar_t* TestCameraStatusText(int status)
{
    switch (status) {
    case (int)CaptureStatus::SUCCESS:
        return EdgeGlow_Text(L"成功", L"Success");
    case (int)CaptureStatus::DEVICE_BUSY:
        return EdgeGlow_Text(L"设备被占用", L"Device busy");
    case (int)CaptureStatus::NO_CAMERA_FOUND:
        return EdgeGlow_Text(L"未检测到摄像头", L"No camera found");
    case (int)CaptureStatus::CAPTURE_FAILED:
        return EdgeGlow_Text(L"采集失败", L"Capture failed");
    default:
        return EdgeGlow_Text(L"尚未采集", L"No sample");
    }
}

void PrepareConfigAndLogger()
{
    DeleteDirectoryIfExists(ExeIniPath());
    DeleteFileIfExists(ExeIniPath());
    DeleteFileIfExists(FallbackIniPath());
    Log_Init();
    Log_SetLevel(LOG_LEVEL_INFO);
    Config_Init();
    LOG_INFO(L"diagnostics-test-marker");
    TestStub_ResetPauseState();
}

bool HasOnlyCrlfLineEndings(const std::wstring& text)
{
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\n' && (i == 0 || text[i - 1] != L'\r')) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST_CASE(Diagnostics_NullStateReturnsEmpty)
{
    CHECK_TRUE(BuildDiagnosticsText(nullptr).empty());
}

TEST_CASE(Diagnostics_DetailedContentAndCrlf)
{
    PrepareConfigAndLogger();

    SharedState state;
    state.current_state.store(AppState::SLOUCHING);
    state.fatigue_score.store(123.4f);
    state.runtime_status.store(static_cast<uint8_t>(RuntimeStatus::RUNNING));
    state.calib_status.store(2);

    AcquireSRWLockExclusive(&state.calib_lock);
    state.has_baseline = true;
    state.baseline_pose.shoulder_width_px = 0.25f;
    state.baseline_pose.nose_to_shoulder_dy = 0.15f;
    ReleaseSRWLockExclusive(&state.calib_lock);

    AcquireSRWLockExclusive(&state.telemetry_lock);
    Telemetry& t = state.telemetry;
    t.mock_mode = IsMockBuild();
    t.camera_status = 0;
    t.avg_luma = 88.5f;
    t.capture_ms = 123.4f;
    t.inference_ms = 5.5f;
    t.overlay_ms = 1.2f;
    t.shoulder_width = 0.21f;
    t.neck_dy = 0.11f;
    t.center_x = 0.51f;
    t.center_y = 0.55f;
    t.avg_confidence = 0.83f;
    t.present = true;
    t.presence_state = 0;
    t.presence_confidence = 0.91f;
    t.leaning = true;
    t.head_down = false;
    t.static_posture = false;
    t.low_light = false;
    t.overlay_visible = true;
    t.overlay_last_ok = true;
    t.fullscreen_suppressed = false;
    t.overlay_monitor_count = 3;
    t.keypoints[0] = DebugKeypoint{0.51f, 0.31f, 0.92f};
    t.keypoints[1] = DebugKeypoint{0.44f, 0.29f, 0.81f};
    t.keypoints[2] = DebugKeypoint{0.56f, 0.29f, 0.82f};
    t.keypoints[3] = DebugKeypoint{0.40f, 0.55f, 0.91f};
    t.keypoints[4] = DebugKeypoint{0.60f, 0.55f, 0.93f};
    t.keypoints[5] = DebugKeypoint{0.30f, 0.75f, 0.71f};
    t.keypoints[6] = DebugKeypoint{0.70f, 0.75f, 0.72f};
    t.last_sample_tick_ms = GetTickCount64() - 1000ULL;
    ReleaseSRWLockExclusive(&state.telemetry_lock);

    TestStub_SetUserPaused(false);
    TestStub_SetSystemSuspended(false);

    const std::wstring text = BuildDiagnosticsText(&state);
    CHECK_TRUE(HasOnlyCrlfLineEndings(text));

    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"EdgeGlow 诊断信息 (V" EDGEGLOW_VERSION_TEXT L")",
                                   L"EdgeGlow Diagnostics (v" EDGEGLOW_VERSION_TEXT L")"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"运行时状态: 运行中 (1)", L"Runtime status: Running (1)"));
    CHECK_WSCONTAINS(text.c_str(),
                     IsMockBuild()
                         ? EdgeGlow_Text(L"推理模式: MOCK", L"Inference mode: MOCK")
                         : EdgeGlow_Text(L"推理模式: REAL", L"Inference mode: REAL"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"当前状态: 不良姿态 (1)",
                                   L"Current state: Poor posture (1)"));
    CHECK_WSCONTAINS(text.c_str(), EdgeGlow_Text(L"工作负荷: 123.4", L"Work load: 123.4"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"校准状态: 校准成功", L"Calibration: Calibration successful"));
    CHECK_WSCONTAINS(text.c_str(), EdgeGlow_Text(L"用户暂停: 否", L"User paused: No"));
    CHECK_WSCONTAINS(text.c_str(), EdgeGlow_Text(L"系统挂起: 否", L"System suspended: No"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"全屏抑制: 否", L"Fullscreen suppressed: No"));

    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"摄像头状态: 成功 (0)", L"Camera status: Success (0)"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"采集耗时: 123.4 ms", L"Capture time: 123.4 ms"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"推理耗时: 5.5 ms", L"Inference time: 5.5 ms"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"图像平均亮度: 88.5", L"Average luma: 88.5"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"上次采样距今:", L"Last sample:"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"下次采样约", L"next in about"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"几何特征: shoulder_width=0.2100 neck_dy=0.1100 center=(0.510, 0.550) avg_conf=0.830",
                                   L"Geometry: shoulder_width=0.2100 neck_dy=0.1100 center=(0.510, 0.550) avg_conf=0.830"));
    CHECK_WSCONTAINS(text.c_str(), EdgeGlow_Text(L"鼻尖", L"Nose"));
    CHECK_WSCONTAINS(text.c_str(), L"x=0.510 y=0.310 score=0.92");
    CHECK_WSCONTAINS(text.c_str(), L"score=0.71");
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"[17 关键点 (模型输出，letterbox 坐标)]",
                                   L"[17 keypoints (model output, letterbox coords)]"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"16 右踝", L"16 Right ankle"));

    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"显示器数量: 3", L"Monitor count: 3"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"当前可见: 是", L"Currently visible: Yes"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"上次绘制: 成功", L"Last render: Success"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"更新耗时: 1.2 ms", L"Update time: 1.2 ms"));

    CHECK_WSCONTAINS(text.c_str(), L"HasBaseline: 1");
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"基准肩宽: 0.2500", L"Baseline shoulder: 0.2500"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"基准颈距: 0.1500",
                                   L"Baseline neck distance: 0.1500"));

    CHECK_WSCONTAINS(text.c_str(), Config_GetIniPath());
    CHECK_WSCONTAINS(text.c_str(), Log_GetDirectory());
    CHECK_WSCONTAINS(text.c_str(), Log_GetCurrentFilePath());
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"日志级别: INFO", L"Log level: INFO"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"最近错误: 无", L"Recent error: none"));
}

TEST_CASE(Diagnostics_ErrorStatesAndNoSample)
{
    PrepareConfigAndLogger();

    SharedState state;
    state.current_state.store(AppState::AWAY_RESTING);
    state.fatigue_score.store(-5.0f);
    state.runtime_status.store(static_cast<uint8_t>(RuntimeStatus::CAMERA_ERROR));
    state.calib_status.store(4);

    AcquireSRWLockExclusive(&state.telemetry_lock);
    Telemetry& t = state.telemetry;
    t.camera_status = 3;
    t.present = false;
    t.presence_state = 1;
    t.leaning = false;
    t.head_down = true;
    t.static_posture = true;
    t.low_light = true;
    t.overlay_visible = false;
    t.overlay_last_ok = false;
    t.fullscreen_suppressed = true;
    t.overlay_monitor_count = 0;
    t.last_sample_tick_ms = 0;
    t.last_error_code = 42;
    wcscpy(t.last_error, L"boom");
    ReleaseSRWLockExclusive(&state.telemetry_lock);

    TestStub_SetUserPaused(true);
    TestStub_SetSystemSuspended(true);

    const std::wstring text = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"运行时状态: 摄像头异常 (2)",
                                   L"Runtime status: Camera error (2)"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"当前状态: 离开恢复 (2)",
                                   L"Current state: Away / resting (2)"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"工作负荷: -5.0", L"Work load: -5.0"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"校准状态: 校准失败：配置写入失败",
                                   L"Calibration: Calibration failed: config write error"));
    CHECK_WSCONTAINS(text.c_str(), EdgeGlow_Text(L"用户暂停: 是", L"User paused: Yes"));
    CHECK_WSCONTAINS(text.c_str(), EdgeGlow_Text(L"系统挂起: 是", L"System suspended: Yes"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"全屏抑制: 是", L"Fullscreen suppressed: Yes"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"摄像头状态: 采集失败 (3)",
                                   L"Camera status: Capture failed (3)"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"上次采样: 尚无", L"Last sample: none"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"当前可见: 否", L"Currently visible: No"));
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"上次绘制: 失败", L"Last render: Failed"));
    CHECK_WSCONTAINS(text.c_str(), L"HasBaseline: 0");
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"最近错误: code=42 msg=boom",
                                   L"Recent error: code=42 msg=boom"));

    // Elapsed time >= sample interval hits the zero-remaining branch.
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_sample_tick_ms = GetTickCount64() - 20000ULL;
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring lateText = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(lateText.c_str(),
                     EdgeGlow_Text(L"下次采样约 0 秒后", L"next in about 0 sec"));

    // A future timestamp hits the defensive guard and reports zero elapsed.
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_sample_tick_ms = GetTickCount64() + 60000ULL;
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring futureText = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(futureText.c_str(),
                     EdgeGlow_Text(L"上次采样距今: 0 秒，下次采样约 5 秒后",
                                   L"Last sample: 0 sec ago, next in about 5 sec"));

    // 自适应采样周期：telemetry 中的当前周期优先于配置默认值。
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_sample_tick_ms = GetTickCount64();
    state.telemetry.sample_interval_sec = 30;
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring adaptiveText = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(adaptiveText.c_str(),
                     EdgeGlow_Text(L"上次采样距今: 0 秒，下次采样约 30 秒后",
                                   L"Last sample: 0 sec ago, next in about 30 sec"));

    // Error code 0 with a non-empty message covers the second OR condition.
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_error_code = 0;
    wcscpy(state.telemetry.last_error, L"only message");
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring messageOnly = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(messageOnly.c_str(),
                     EdgeGlow_Text(L"最近错误: code=0 msg=only message",
                                   L"Recent error: code=0 msg=only message"));

    TestStub_ResetPauseState();
}

TEST_CASE(Diagnostics_AllStatusMappings)
{
    PrepareConfigAndLogger();

    struct Mapping {
        int value;
        const wchar_t* text;
    };

    const int cameras[] = {-1, 0, 1, 2, 3};
    for (const int cameraStatus : cameras) {
        SharedState state;
        state.telemetry.camera_status = cameraStatus;
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128,
                 EdgeGlow_Text(L"摄像头状态: %ls (%d)", L"Camera status: %ls (%d)"),
                 TestCameraStatusText(cameraStatus), cameraStatus);
        CHECK_WSCONTAINS(text.c_str(), needle);
    }

    const int calibs[] = {0, 1, 2, 3, 4};
    for (const int calibStatus : calibs) {
        SharedState state;
        state.calib_status.store(calibStatus);
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128,
                 EdgeGlow_Text(L"校准状态: %ls", L"Calibration: %ls"),
                 CalibStatusText(calibStatus));
        CHECK_WSCONTAINS(text.c_str(), needle);
    }

    const RuntimeStatus runtimes[] = {
        RuntimeStatus::STARTING, RuntimeStatus::RUNNING,
        RuntimeStatus::CAMERA_ERROR, RuntimeStatus::MODEL_ERROR,
        RuntimeStatus::INFERENCE_ERROR, RuntimeStatus::STOPPED
    };
    for (const RuntimeStatus runtime : runtimes) {
        SharedState state;
        state.runtime_status.store(static_cast<uint8_t>(runtime));
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128,
                 EdgeGlow_Text(L"运行时状态: %ls (%d)",
                               L"Runtime status: %ls (%d)"),
                 RuntimeStatusText(runtime), (int)runtime);
        CHECK_WSCONTAINS(text.c_str(), needle);
    }

    const AppState appStates[] = {
        AppState::NORMAL_WORK, AppState::SLOUCHING, AppState::AWAY_RESTING,
        AppState::PAUSED_MANUAL, AppState::PAUSED_MEETING, AppState::PAUSED_SYSTEM
    };
    for (const AppState appState : appStates) {
        SharedState state;
        state.current_state.store(appState);
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128,
                 EdgeGlow_Text(L"当前状态: %ls (%d)",
                               L"Current state: %ls (%d)"),
                 AppStateText(appState), (int)appState);
        CHECK_WSCONTAINS(text.c_str(), needle);
    }
}

TEST_CASE(Diagnostics_LogNotWrittenBranch)
{
    DeleteDirectoryIfExists(ExeIniPath());
    DeleteFileIfExists(ExeIniPath());
    DeleteFileIfExists(FallbackIniPath());

    Log_Shutdown();
    Log_SetLevel(LOG_LEVEL_ERROR);
    Log_Init();
    Config_Init(); // INFO log is filtered, so no log file has been created yet.

    SharedState state;
    const std::wstring text = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(text.c_str(),
                     EdgeGlow_Text(L"当前日志: （尚未写入）",
                                   L"Current log: (not written)"));

    Log_SetLevel(LOG_LEVEL_INFO);
    Log_Init();
    Config_Init();
}
