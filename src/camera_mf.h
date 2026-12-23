#pragma once
#include <windows.h>
#include <stdint.h>

enum class CaptureStatus {
    SUCCESS = 0,
    DEVICE_BUSY,      // 被腾讯会议/Zoom/OBS等占用
    NO_CAMERA_FOUND,  // 未检测到可用摄像头
    CAPTURE_FAILED    // 硬件读取异常
};

// 192x192 模型输入中有效图像区域（letterbox 等比例缩放后的居中区域），
// 用于将推理输出的归一化关键点坐标映射回原始画面坐标。
struct CaptureTransform {
    int src_width = 0;
    int src_height = 0;
    int content_x = 0;
    int content_y = 0;
    int content_width = 0;
    int content_height = 0;
};

// 初始化与反初始化（在 Worker Thread 生命周期首尾各调用一次）
bool Camera_InitSubsystem();
void Camera_ShutdownSubsystem();

// 脉冲式抓拍一帧：打开设备 -> 自适应预热至 AE/AWB 收敛 -> 面积平均缩放并居中填充到 192x192 RGB24 ->
// 立即关闭设备并擦除原始内存。
// out_rgb192 必须是指向至少 192 * 192 * 3 字节的静态缓冲区。
CaptureStatus Camera_CaptureFrame192(uint8_t* out_rgb192, float* out_avg_luma,
                                     CaptureTransform* out_transform);
