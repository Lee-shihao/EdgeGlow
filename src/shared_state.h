#pragma once

#include <windows.h>

#include "inference.h"
#include "localization.h"

#include <atomic>
#include <stdint.h>

enum class AppState : uint8_t {
    NORMAL_WORK = 0,      // 正常在位工作
    SLOUCHING,            // 检测到低头/前倾/僵硬
    AWAY_RESTING,         // 离开座位恢复中
    PAUSED_MANUAL,        // 用户手动暂停
    PAUSED_MEETING,       // 摄像头被会议软件占用，静默挂起
    PAUSED_SYSTEM,        // 锁屏 / 休眠 / 全屏独占挂起
    UNKNOWN,
    LOW_ACTIVITY
};

enum class RuntimeStatus : uint8_t {
    STARTING = 0,
    RUNNING,
    CAMERA_ERROR,
    MODEL_ERROR,
    INFERENCE_ERROR,
    STOPPED
};

struct PoseMetrics {
    float shoulder_width_px;   // 双肩像素间距（衡量前倾距离）
    float nose_to_shoulder_dy; // 鼻尖到双肩中点的垂直距离（衡量低头程度）
    float center_x;            // 人体中心 X 坐标（衡量静止僵硬程度）
    float center_y;            // 人体中心 Y 坐标
    float avg_confidence;      // 关键点平均置信度
};

struct DebugKeypoint {
    float x = 0.0f;
    float y = 0.0f;
    float score = 0.0f;
};

struct Telemetry {
    bool mock_mode = false;
    int camera_status = -1;
    float avg_luma = 0.0f;
    float capture_ms = 0.0f;
    float inference_ms = 0.0f;
    float overlay_ms = 0.0f;
    float shoulder_width = 0.0f;
    float neck_dy = 0.0f;
    float center_x = 0.0f;
    float center_y = 0.0f;
    float avg_confidence = 0.0f;
    bool present = false;
    int presence_state = 2;          // PresenceState 枚举值，初始 UNKNOWN
    float presence_confidence = 0.0f;
    bool pose_usable = false;
    bool leaning = false;
    bool head_down = false;
    bool static_posture = false;
    bool low_light = false;
    bool overlay_visible = false;
    bool overlay_last_ok = false;
    bool fullscreen_suppressed = false;
    int overlay_monitor_count = 0;
    unsigned long last_error_code = 0;
    wchar_t last_error[160] = {};
    unsigned long long last_sample_tick_ms = 0;
    int sample_interval_sec = 0;      // 当前生效的采样周期（含自适应降频）；0=未设置
    int calibration_samples = 0;
    DebugKeypoint keypoints[7] = {};

    // 调试预览：192x192 letterbox 帧与推理输出的 17 个原始关键点。
    // 与上面的 keypoints（已映射回原图坐标）分开保存，方便骨架叠加显示。
    bool preview_valid = false;
    uint8_t preview_frame[192 * 192 * 3] = {};
    DebugKeypoint preview_keypoints[EG_INFERENCE_KEYPOINTS] = {};
};

struct SharedState {
    std::atomic<AppState> current_state{AppState::NORMAL_WORK};
    std::atomic<float>    fatigue_score{0.0f};      // 工作负荷：100 = 提醒阈值，超过后继续累加用于增强光晕
    std::atomic<bool>     reminder_active{false};  // 工作休息提醒（带迟滞）
    std::atomic<unsigned long long> posture_reminder_until_ms{0};
    std::atomic<bool>     calibrate_request{false}; // UI 线程置位，Worker 线程执行基准坐姿校准
    std::atomic<bool>     reset_request{false};     // UI 线程置位，手动清零疲劳值
    std::atomic<unsigned long long> test_glow_started_ms{0};
    std::atomic<bool>     test_glow_active{false};  // UI 线程预览 8 秒边缘光标志
    std::atomic<bool>     test_solid_active{false}; // 固定纯红边框诊断测试标志
    std::atomic<bool>     is_running{true};         // 进程退出标志

    // 运行状态与诊断遥测
    std::atomic<uint8_t>  runtime_status{static_cast<uint8_t>(RuntimeStatus::STARTING)};
    std::atomic<int>      calib_status{0}; // 0 空闲, 1 等待采样, 2 成功, 3 无有效姿态, 4 配置写入失败

    // 校准基准值（受 SRWLOCK 保护）
    SRWLOCK               calib_lock = SRWLOCK_INIT;
    PoseMetrics           baseline_pose{};
    bool                  has_baseline = false;

    // 供 UI/调试面板读取的最近一次采样快照（受 SRWLOCK 保护）
    SRWLOCK               telemetry_lock = SRWLOCK_INIT;
    Telemetry             telemetry{};

    // 当日工作统计只读快照（受 telemetry_lock 保护）
    float                 today_work_sec{0.0f};
    float                 today_rest_sec{0.0f};
    float                 today_poor_sec{0.0f};
    float                 today_unknown_sec{0.0f};
    float                 current_streak_sec{0.0f};
    float                 longest_streak_sec{0.0f};
    uint32_t              today_reminders{0};
};

inline bool IsMockBuild()
{
#ifdef ENABLE_ONNX_MOCK
    return true;
#else
    return false;
#endif
}

inline const wchar_t* AppStateText(AppState state)
{
    switch (state) {
    case AppState::NORMAL_WORK:        return EdgeGlow_Text(L"正常", L"Normal");
    case AppState::SLOUCHING:          return EdgeGlow_Text(L"不良姿态", L"Poor posture");
    case AppState::AWAY_RESTING:       return EdgeGlow_Text(L"离开恢复", L"Away / resting");
    case AppState::PAUSED_MANUAL:      return EdgeGlow_Text(L"手动暂停", L"Manually paused");
    case AppState::PAUSED_MEETING:     return EdgeGlow_Text(L"会议占用", L"Meeting / camera occupied");
    case AppState::PAUSED_SYSTEM:      return EdgeGlow_Text(L"系统挂起", L"System suspended");
    case AppState::UNKNOWN:            return EdgeGlow_Text(L"暂无法判断", L"Awaiting reliable observation");
    case AppState::LOW_ACTIVITY:       return EdgeGlow_Text(L"久未活动", L"Low activity");
    default:                           return EdgeGlow_Text(L"未知", L"Unknown");
    }
}

inline const wchar_t* RuntimeStatusText(RuntimeStatus status)
{
    switch (status) {
    case RuntimeStatus::STARTING:        return EdgeGlow_Text(L"启动中", L"Starting");
    case RuntimeStatus::RUNNING:         return EdgeGlow_Text(L"运行中", L"Running");
    case RuntimeStatus::CAMERA_ERROR:    return EdgeGlow_Text(L"摄像头异常", L"Camera error");
    case RuntimeStatus::MODEL_ERROR:      return EdgeGlow_Text(L"模型异常", L"Model error");
    case RuntimeStatus::INFERENCE_ERROR:  return EdgeGlow_Text(L"推理异常", L"Inference error");
    case RuntimeStatus::STOPPED:          return EdgeGlow_Text(L"已停止", L"Stopped");
    default:                              return EdgeGlow_Text(L"未知", L"Unknown");
    }
}

inline const wchar_t* CalibStatusText(int status)
{
    switch (status) {
    case 0:  return EdgeGlow_Text(L"未校准", L"Not calibrated");
    case 1:  return EdgeGlow_Text(L"等待采样...", L"Waiting for sample...");
    case 2:  return EdgeGlow_Text(L"校准成功", L"Calibration successful");
    case 3:  return EdgeGlow_Text(L"校准失败：未检测到有效姿态", L"Calibration failed: no valid pose");
    case 4:  return EdgeGlow_Text(L"校准失败：配置写入失败", L"Calibration failed: config write error");
    default: return EdgeGlow_Text(L"未知", L"Unknown");
    }
}
