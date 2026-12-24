#include "diagnostics.h"

#include "camera_mf.h"
#include "config.h"
#include "logger/logger.h"
#include "localization.h"
#include "tray_win32.h"
#include "version.h"

#include <windows.h>

#include <stdarg.h>
#include <cwchar>

namespace {

void AddLine(std::wstring& text, const wchar_t* format, ...)
{
    wchar_t line[1024];
    va_list args;
    va_start(args, format);
    (void)vswprintf(line, sizeof(line) / sizeof(line[0]), format, args);
    va_end(args);
    line[(sizeof(line) / sizeof(line[0])) - 1] = L'\0';
    text += line;
}

const wchar_t* CameraStatusText(int status)
{
    switch (status) {
    case (int)CaptureStatus::SUCCESS:          return EdgeGlow_Text(L"成功", L"Success");
    case (int)CaptureStatus::DEVICE_BUSY:      return EdgeGlow_Text(L"设备被占用", L"Device busy");
    case (int)CaptureStatus::NO_CAMERA_FOUND:  return EdgeGlow_Text(L"未检测到摄像头", L"No camera found");
    case (int)CaptureStatus::CAPTURE_FAILED:   return EdgeGlow_Text(L"采集失败", L"Capture failed");
    default:                                   return EdgeGlow_Text(L"尚未采集", L"No sample");
    }
}

const wchar_t* BoolText(bool value)
{
    return value
               ? EdgeGlow_Text(L"是", L"Yes")
               : EdgeGlow_Text(L"否", L"No");
}

} // namespace

std::wstring BuildDiagnosticsText(SharedState* state)
{
    std::wstring text;
    if (state == nullptr) {
        return text;
    }

    Telemetry snapshot;
    AcquireSRWLockShared(&state->telemetry_lock);
    snapshot = state->telemetry;
    ReleaseSRWLockShared(&state->telemetry_lock);

    const EdgeGlowConfig* config = Config_Get();
    const AppState app_state = state->current_state.load();
    const RuntimeStatus runtime = static_cast<RuntimeStatus>(state->runtime_status.load());
    const float score = state->fatigue_score.load();
    const int calib_status = state->calib_status.load();

    PoseMetrics baseline{};
    bool has_baseline = false;
    AcquireSRWLockShared(&state->calib_lock);
    has_baseline = state->has_baseline;
    baseline = state->baseline_pose;
    ReleaseSRWLockShared(&state->calib_lock);

    SYSTEMTIME now = {};
    GetLocalTime(&now);

    unsigned long long elapsed_seconds = 0;
    long long remaining_seconds = 0;
    if (snapshot.last_sample_tick_ms > 0) {
        const unsigned long long now_tick = GetTickCount64();
        if (now_tick >= snapshot.last_sample_tick_ms) {
            elapsed_seconds = (now_tick - snapshot.last_sample_tick_ms) / 1000ULL;
        }
        const int interval = snapshot.sample_interval_sec > 0
                                 ? snapshot.sample_interval_sec
                                 : config->sample_interval_sec;
        if (interval > (int)elapsed_seconds) {
            remaining_seconds = (long long)interval -
                                (long long)elapsed_seconds;
        }
    }

    AddLine(text, EdgeGlow_Text(L"EdgeGlow 诊断信息 (V%ls)\n",
                                L"EdgeGlow Diagnostics (v%ls)\n"),
            EDGEGLOW_VERSION_TEXT);
    AddLine(text, EdgeGlow_Text(L"时间: %04u-%02u-%02u %02u:%02u:%02u\n\n",
                                L"Time: %04u-%02u-%02u %02u:%02u:%02u\n\n"),
            now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond);

    AddLine(text, EdgeGlow_Text(L"[运行状态]\n", L"[Runtime]\n"));
    AddLine(text, EdgeGlow_Text(L"运行时状态: %ls (%d)\n", L"Runtime status: %ls (%d)\n"),
            RuntimeStatusText(runtime), (int)runtime);
    AddLine(text, EdgeGlow_Text(L"推理模式: %ls\n", L"Inference mode: %ls\n"),
            IsMockBuild()
                ? EdgeGlow_Text(L"MOCK（模拟关键点，非真实视觉识别）",
                                L"MOCK (simulated keypoints)")
                : L"REAL (ONNX Runtime)");
    AddLine(text, EdgeGlow_Text(L"当前状态: %ls (%d)\n",
                                L"Current state: %ls (%d)\n"),
            AppStateText(app_state), (int)app_state);
    AddLine(text, EdgeGlow_Text(L"工作负荷: %.1f\n", L"Work load: %.1f\n"), score);
    AddLine(text, EdgeGlow_Text(L"当日累计工作: %.1f 分钟  累计休息: %.1f 分钟\n",
                                L"Today work: %.1f min  Rest: %.1f min\n"),
            state->today_work_sec / 60.0f, state->today_rest_sec / 60.0f);
    AddLine(text, EdgeGlow_Text(L"当前连续在岗: %.1f 分钟  最长连续在岗: %.1f 分钟\n",
                                L"Current streak: %.1f min  Longest streak: %.1f min\n"),
            state->current_streak_sec / 60.0f, state->longest_streak_sec / 60.0f);
    AddLine(text, EdgeGlow_Text(L"当日提醒次数: %u  不良姿态累计: %.1f 分钟\n",
                                L"Today reminders: %u  Poor posture: %.1f min\n"),
            state->today_reminders, state->today_poor_sec / 60.0f);
    AddLine(text, EdgeGlow_Text(L"校准状态: %ls\n", L"Calibration: %ls\n"),
            CalibStatusText(calib_status));
    AddLine(text, EdgeGlow_Text(L"校准样本: %d/5\n未知观测: %.1f 分钟\n",
                                L"Calibration samples: %d/5\nUnknown observations: %.1f min\n"),
            snapshot.calibration_samples, state->today_unknown_sec / 60.0f);
    AddLine(text, EdgeGlow_Text(L"用户暂停: %ls\n", L"User paused: %ls\n"),
            BoolText(Tray_IsUserPaused()));
    AddLine(text, EdgeGlow_Text(L"系统挂起: %ls\n", L"System suspended: %ls\n"),
            BoolText(Tray_IsSystemSuspended()));
    AddLine(text, EdgeGlow_Text(L"全屏抑制: %ls\n\n", L"Fullscreen suppressed: %ls\n\n"),
            BoolText(snapshot.fullscreen_suppressed));

    AddLine(text, EdgeGlow_Text(L"[采样与推理]\n", L"[Sampling and inference]\n"));
    AddLine(text, EdgeGlow_Text(L"摄像头状态: %ls (%d)\n", L"Camera status: %ls (%d)\n"),
            CameraStatusText(snapshot.camera_status), snapshot.camera_status);
    AddLine(text, EdgeGlow_Text(L"采集耗时: %.1f ms\n", L"Capture time: %.1f ms\n"),
            snapshot.capture_ms);
    AddLine(text, EdgeGlow_Text(L"推理耗时: %.1f ms\n", L"Inference time: %.1f ms\n"),
            snapshot.inference_ms);
    AddLine(text, EdgeGlow_Text(L"图像平均亮度: %.1f\n", L"Average luma: %.1f\n"),
            snapshot.avg_luma);
    if (snapshot.last_sample_tick_ms > 0) {
        AddLine(text, EdgeGlow_Text(L"上次采样距今: %llu 秒，下次采样约 %lld 秒后\n",
                                    L"Last sample: %llu sec ago, next in about %lld sec\n"),
                elapsed_seconds, remaining_seconds);
    } else {
        AddLine(text, EdgeGlow_Text(L"上次采样: 尚无\n", L"Last sample: none\n"));
    }
    AddLine(text, EdgeGlow_Text(
                L"姿态判定: usable=%ls present=%ls presence_conf=%.2f leaning=%ls head_down=%ls static=%ls low_light=%ls\n",
                L"Pose result: usable=%ls present=%ls presence_conf=%.2f leaning=%ls head_down=%ls static=%ls low_light=%ls\n"),
            BoolText(snapshot.pose_usable),
            BoolText(snapshot.present), snapshot.presence_confidence,
            BoolText(snapshot.leaning), BoolText(snapshot.head_down),
            BoolText(snapshot.static_posture), BoolText(snapshot.low_light));
    AddLine(text, EdgeGlow_Text(
                L"几何特征: shoulder_width=%.4f neck_dy=%.4f center=(%.3f, %.3f) avg_conf=%.3f\n\n",
                L"Geometry: shoulder_width=%.4f neck_dy=%.4f center=(%.3f, %.3f) avg_conf=%.3f\n\n"),
            snapshot.shoulder_width, snapshot.neck_dy, snapshot.center_x, snapshot.center_y,
            snapshot.avg_confidence);

    static const wchar_t* const kKeypointNamesZh[7] = {
        L"鼻尖", L"左耳", L"右耳", L"左肩", L"右肩", L"左腕", L"右腕"
    };
    static const wchar_t* const kKeypointNamesEn[7] = {
        L"Nose", L"Left ear", L"Right ear", L"Left shoulder",
        L"Right shoulder", L"Left wrist", L"Right wrist"
    };
    AddLine(text, EdgeGlow_Text(L"[上半身 7 关键点 (x, y, score)]\n",
                                L"[Upper-body 7 keypoints (x, y, score)]\n"));
    for (int i = 0; i < 7; ++i) {
        AddLine(text, L"%ls x=%.3f y=%.3f score=%.2f\n",
                EdgeGlow_Text(kKeypointNamesZh[i], kKeypointNamesEn[i]),
                snapshot.keypoints[i].x, snapshot.keypoints[i].y, snapshot.keypoints[i].score);
    }
    AddLine(text, L"\n");

    static const wchar_t* const kAllKeypointNamesZh[EG_INFERENCE_KEYPOINTS] = {
        L"鼻尖", L"左眼", L"右眼", L"左耳", L"右耳",
        L"左肩", L"右肩", L"左肘", L"右肘", L"左腕",
        L"右腕", L"左髋", L"右髋", L"左膝", L"右膝", L"左踝", L"右踝"
    };
    static const wchar_t* const kAllKeypointNamesEn[EG_INFERENCE_KEYPOINTS] = {
        L"Nose", L"Left eye", L"Right eye", L"Left ear", L"Right ear",
        L"Left shoulder", L"Right shoulder", L"Left elbow", L"Right elbow",
        L"Left wrist", L"Right wrist", L"Left hip", L"Right hip",
        L"Left knee", L"Right knee", L"Left ankle", L"Right ankle"
    };
    AddLine(text, EdgeGlow_Text(L"[17 关键点 (模型输出，letterbox 坐标)]\n",
                                L"[17 keypoints (model output, letterbox coords)]\n"));
    for (int i = 0; i < EG_INFERENCE_KEYPOINTS; ++i) {
        const DebugKeypoint& kp = snapshot.preview_keypoints[i];
        AddLine(text, L"%02d %ls x=%.3f y=%.3f score=%.2f\n", i,
                EdgeGlow_Text(kAllKeypointNamesZh[i], kAllKeypointNamesEn[i]),
                kp.x, kp.y, kp.score);
    }
    AddLine(text, L"\n");

    AddLine(text, L"[Overlay]\n");
    AddLine(text, EdgeGlow_Text(L"显示器数量: %d\n", L"Monitor count: %d\n"),
            snapshot.overlay_monitor_count);
    AddLine(text, EdgeGlow_Text(L"当前可见: %ls\n", L"Currently visible: %ls\n"),
            BoolText(snapshot.overlay_visible));
    AddLine(text, EdgeGlow_Text(L"上次绘制: %ls\n", L"Last render: %ls\n"),
            snapshot.overlay_last_ok
                ? EdgeGlow_Text(L"成功", L"Success")
                : EdgeGlow_Text(L"失败", L"Failed"));
    AddLine(text, EdgeGlow_Text(L"更新耗时: %.1f ms\n\n", L"Update time: %.1f ms\n\n"),
            snapshot.overlay_ms);

    AddLine(text, EdgeGlow_Text(L"[坐姿基准]\n", L"[Posture calibration]\n"));
    AddLine(text, L"HasBaseline: %d\n", has_baseline ? 1 : 0);
    AddLine(text, EdgeGlow_Text(L"基准肩宽: %.4f\n", L"Baseline shoulder: %.4f\n"),
            baseline.shoulder_width_px);
    AddLine(text, EdgeGlow_Text(L"基准颈距: %.4f\n\n", L"Baseline neck distance: %.4f\n\n"),
            baseline.nose_to_shoulder_dy);

    AddLine(text, EdgeGlow_Text(L"[配置与日志]\n", L"[Config and logs]\n"));
    AddLine(text, EdgeGlow_Text(L"配置文件: %ls\n", L"Config file: %ls\n"),
            Config_GetIniPath());
    AddLine(text, EdgeGlow_Text(L"日志目录: %ls\n", L"Log directory: %ls\n"),
            Log_GetDirectory());
    AddLine(text, EdgeGlow_Text(L"当前日志: %ls\n", L"Current log: %ls\n"),
            Log_GetCurrentFilePath()[0] != L'\0'
                ? Log_GetCurrentFilePath()
                : EdgeGlow_Text(L"（尚未写入）", L"(not written)"));
    AddLine(text, EdgeGlow_Text(L"日志级别: %ls\n", L"Log level: %ls\n"),
            Log_GetLevelName());
    if (snapshot.last_error_code != 0 || snapshot.last_error[0] != L'\0') {
        AddLine(text, EdgeGlow_Text(L"最近错误: code=%lu msg=%ls\n",
                                    L"Recent error: code=%lu msg=%ls\n"),
                snapshot.last_error_code, snapshot.last_error);
    } else {
        AddLine(text, EdgeGlow_Text(L"最近错误: 无\n", L"Recent error: none\n"));
    }

    std::wstring normalized;
    normalized.reserve(text.size() + 64);
    for (wchar_t ch : text) {
        if (ch == L'\n') {
            normalized += L"\r\n";
        } else {
            normalized += ch;
        }
    }
    return normalized;
}
