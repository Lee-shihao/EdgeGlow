#pragma once
#include <windows.h>
#include <stdint.h>

enum class CaptureStatus {
    SUCCESS = 0,
    DEVICE_BUSY,      // 被腾讯会议/Zoom/OBS等占用
    NO_CAMERA_FOUND,  // 未检测到可用摄像头
    CAPTURE_FAILED    // 硬件读取异常
};

// 初始化与反初始化（在 Worker Thread 生命周期首尾各调用一次）
bool Camera_InitSubsystem();
void Camera_ShutdownSubsystem();

// 脉冲式抓拍一帧：打开设备 -> 跳过前3帧 -> 捕获第4帧 -> 缩放至 192x192 RGB24 -> 立即关闭设备并擦除原始内存
// out_rgb192 必须是指向至少 192 * 192 * 3 字节的静态缓冲区
CaptureStatus Camera_CaptureFrame192(uint8_t* out_rgb192, float* out_avg_luma);
