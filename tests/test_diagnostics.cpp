#include "test_framework.h"

#include "config.h"
#include "diagnostics.h"
#include "logger/logger.h"
#include "shared_state.h"
#include "test_helpers.h"
#include "test_stubs.h"
#include "version.h"

#include <cwchar>
#include <cstdio>
#include <string>

namespace {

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
    t.stretching = false;
    t.leaning = true;
    t.head_down = false;
    t.stiff = false;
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

    CHECK_WSCONTAINS(text.c_str(), L"EdgeGlow 诊断信息 (V" EDGEGLOW_VERSION_TEXT L")");
    CHECK_WSCONTAINS(text.c_str(), L"运行时状态: 运行中 (1)");
    CHECK_WSCONTAINS(text.c_str(), IsMockBuild() ? L"推理模式: MOCK" : L"推理模式: REAL");
    CHECK_WSCONTAINS(text.c_str(), L"当前姿态状态: 不良姿态 (1)");
    CHECK_WSCONTAINS(text.c_str(), L"疲劳度: 123.4%");
    CHECK_WSCONTAINS(text.c_str(), L"校准状态: 校准成功");
    CHECK_WSCONTAINS(text.c_str(), L"用户暂停: 否");
    CHECK_WSCONTAINS(text.c_str(), L"系统挂起: 否");
    CHECK_WSCONTAINS(text.c_str(), L"全屏抑制: 否");

    CHECK_WSCONTAINS(text.c_str(), L"摄像头状态: 成功 (0)");
    CHECK_WSCONTAINS(text.c_str(), L"采集耗时: 123.4 ms");
    CHECK_WSCONTAINS(text.c_str(), L"推理耗时: 5.5 ms");
    CHECK_WSCONTAINS(text.c_str(), L"图像平均亮度: 88.5");
    CHECK_WSCONTAINS(text.c_str(), L"上次采样距今:");
    CHECK_WSCONTAINS(text.c_str(), L"下次采样约");
    CHECK_WSCONTAINS(text.c_str(), L"present=是 leaning=是 head_down=否 stiff=否 stretching=否 low_light=否");
    CHECK_WSCONTAINS(text.c_str(), L"几何特征: shoulder_width=0.2100 neck_dy=0.1100 center=(0.510, 0.550) avg_conf=0.830");
    CHECK_WSCONTAINS(text.c_str(), L"鼻尖");
    CHECK_WSCONTAINS(text.c_str(), L"x=0.510 y=0.310 score=0.92");
    CHECK_WSCONTAINS(text.c_str(), L"score=0.71");
    CHECK_WSCONTAINS(text.c_str(), L"[17 关键点 (模型输出，letterbox 坐标)]");
    CHECK_WSCONTAINS(text.c_str(), L"16 右踝");

    CHECK_WSCONTAINS(text.c_str(), L"显示器数量: 3");
    CHECK_WSCONTAINS(text.c_str(), L"当前可见: 是");
    CHECK_WSCONTAINS(text.c_str(), L"上次绘制: 成功");
    CHECK_WSCONTAINS(text.c_str(), L"更新耗时: 1.2 ms");

    CHECK_WSCONTAINS(text.c_str(), L"HasBaseline: 1");
    CHECK_WSCONTAINS(text.c_str(), L"基准肩宽: 0.2500");
    CHECK_WSCONTAINS(text.c_str(), L"基准颈距: 0.1500");

    CHECK_WSCONTAINS(text.c_str(), Config_GetIniPath());
    CHECK_WSCONTAINS(text.c_str(), Log_GetDirectory());
    CHECK_WSCONTAINS(text.c_str(), Log_GetCurrentFilePath());
    CHECK_WSCONTAINS(text.c_str(), L"日志级别: INFO");
    CHECK_WSCONTAINS(text.c_str(), L"最近错误: 无");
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
    t.stretching = true;
    t.leaning = false;
    t.head_down = true;
    t.stiff = true;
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
    CHECK_WSCONTAINS(text.c_str(), L"运行时状态: 摄像头异常 (2)");
    CHECK_WSCONTAINS(text.c_str(), L"当前姿态状态: 离开恢复 (2)");
    CHECK_WSCONTAINS(text.c_str(), L"疲劳度: -5.0%");
    CHECK_WSCONTAINS(text.c_str(), L"校准状态: 校准失败：配置写入失败");
    CHECK_WSCONTAINS(text.c_str(), L"用户暂停: 是");
    CHECK_WSCONTAINS(text.c_str(), L"系统挂起: 是");
    CHECK_WSCONTAINS(text.c_str(), L"全屏抑制: 是");
    CHECK_WSCONTAINS(text.c_str(), L"摄像头状态: 采集失败 (3)");
    CHECK_WSCONTAINS(text.c_str(), L"上次采样: 尚无");
    CHECK_WSCONTAINS(text.c_str(), L"present=否 leaning=否 head_down=是 stiff=是 stretching=是 low_light=是");
    CHECK_WSCONTAINS(text.c_str(), L"当前可见: 否");
    CHECK_WSCONTAINS(text.c_str(), L"上次绘制: 失败");
    CHECK_WSCONTAINS(text.c_str(), L"HasBaseline: 0");
    CHECK_WSCONTAINS(text.c_str(), L"最近错误: code=42 msg=boom");

    // Elapsed time >= sample interval hits the zero-remaining branch.
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_sample_tick_ms = GetTickCount64() - 20000ULL;
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring lateText = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(lateText.c_str(), L"下次采样约 0 秒后");

    // A future timestamp hits the defensive guard and reports zero elapsed.
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_sample_tick_ms = GetTickCount64() + 60000ULL;
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring futureText = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(futureText.c_str(), L"上次采样距今: 0 秒，下次采样约 8 秒后");

    // Error code 0 with a non-empty message covers the second OR condition.
    AcquireSRWLockExclusive(&state.telemetry_lock);
    state.telemetry.last_error_code = 0;
    wcscpy(state.telemetry.last_error, L"only message");
    ReleaseSRWLockExclusive(&state.telemetry_lock);
    const std::wstring messageOnly = BuildDiagnosticsText(&state);
    CHECK_WSCONTAINS(messageOnly.c_str(), L"最近错误: code=0 msg=only message");

    TestStub_ResetPauseState();
}

TEST_CASE(Diagnostics_AllStatusMappings)
{
    PrepareConfigAndLogger();

    struct Mapping {
        int value;
        const wchar_t* text;
    };

    const Mapping cameras[] = {
        {-1, L"尚未采集"}, {0, L"成功"}, {1, L"设备被占用"},
        {2, L"未检测到摄像头"}, {3, L"采集失败"}
    };
    for (const Mapping& item : cameras) {
        SharedState state;
        state.telemetry.camera_status = item.value;
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128, L"摄像头状态: %ls (%d)", item.text, item.value);
        CHECK_WSCONTAINS(text.c_str(), needle);
    }

    const Mapping calibs[] = {
        {0, L"未校准"}, {1, L"等待采样..."}, {2, L"校准成功"},
        {3, L"校准失败：未检测到有效姿态"}, {4, L"校准失败：配置写入失败"}
    };
    for (const Mapping& item : calibs) {
        SharedState state;
        state.calib_status.store(item.value);
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128, L"校准状态: %ls", item.text);
        CHECK_WSCONTAINS(text.c_str(), needle);
    }

    const Mapping runtimes[] = {
        {static_cast<int>(RuntimeStatus::STARTING), L"启动中"},
        {static_cast<int>(RuntimeStatus::RUNNING), L"运行中"},
        {static_cast<int>(RuntimeStatus::CAMERA_ERROR), L"摄像头异常"},
        {static_cast<int>(RuntimeStatus::MODEL_ERROR), L"模型异常"},
        {static_cast<int>(RuntimeStatus::INFERENCE_ERROR), L"推理异常"},
        {static_cast<int>(RuntimeStatus::STOPPED), L"已停止"}
    };
    for (const Mapping& item : runtimes) {
        SharedState state;
        state.runtime_status.store(static_cast<uint8_t>(item.value));
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128, L"运行时状态: %ls (%d)", item.text, item.value);
        CHECK_WSCONTAINS(text.c_str(), needle);
    }

    const Mapping appStates[] = {
        {static_cast<int>(AppState::NORMAL_WORK), L"正常"},
        {static_cast<int>(AppState::SLOUCHING), L"不良姿态"},
        {static_cast<int>(AppState::AWAY_RESTING), L"离开恢复"},
        {static_cast<int>(AppState::PAUSED_MANUAL), L"手动暂停"},
        {static_cast<int>(AppState::PAUSED_MEETING), L"会议占用"},
        {static_cast<int>(AppState::PAUSED_SYSTEM), L"系统挂起"},
        {static_cast<int>(AppState::LOW_LIGHT_FALLBACK), L"暗光计时"}
    };
    for (const Mapping& item : appStates) {
        SharedState state;
        state.current_state.store(static_cast<AppState>(item.value));
        const std::wstring text = BuildDiagnosticsText(&state);
        wchar_t needle[128];
        swprintf(needle, 128, L"当前姿态状态: %ls (%d)", item.text, item.value);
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
    CHECK_WSCONTAINS(text.c_str(), L"当前日志: （尚未写入）");

    Log_SetLevel(LOG_LEVEL_INFO);
    Log_Init();
    Config_Init();
}
