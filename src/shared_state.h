#pragma once

#include <windows.h>

#include <atomic>
#include <stdint.h>

enum class AppState : uint8_t {
    NORMAL_WORK = 0,      // 正常在位工作
    SLOUCHING,            // 检测到低头/前倾/僵硬
    AWAY_RESTING,         // 离开座位恢复中
    PAUSED_MANUAL,        // 用户手动暂停
    PAUSED_MEETING,       // 摄像头被会议软件占用，静默挂起
    PAUSED_SYSTEM,        // 锁屏 / 休眠 / 全屏独占挂起
    LOW_LIGHT_FALLBACK    // 暗光环境降级为纯计时模式
};

struct PoseMetrics {
    float shoulder_width_px;   // 双肩像素间距（衡量前倾距离）
    float nose_to_shoulder_dy; // 鼻尖到双肩中点的垂直距离（衡量低头程度）
    float center_x;            // 人体中心 X 坐标（衡量静止僵硬程度）
    float center_y;            // 人体中心 Y 坐标
    float avg_confidence;      // 关键点平均置信度
};

struct SharedState {
    std::atomic<AppState> current_state{AppState::NORMAL_WORK};
    std::atomic<float>    fatigue_score{0.0f};      // 0.0 ~ 100.0 (超过 100 继续累加用于增强光晕)
    std::atomic<bool>     calibrate_request{false}; // UI 线程置位，Worker 线程执行基准坐姿校准
    std::atomic<bool>     reset_request{false};     // UI 线程置位，手动清零疲劳值
    std::atomic<bool>     test_glow_active{false};  // UI 线程预览 3 秒红光标志
    std::atomic<bool>     is_running{true};         // 进程退出标志

    // 校准基准值（受 SRWLOCK 保护）
    SRWLOCK               calib_lock = SRWLOCK_INIT;
    PoseMetrics           baseline_pose{};
    bool                  has_baseline = false;
};
