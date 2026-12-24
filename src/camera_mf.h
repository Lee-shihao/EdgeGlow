#pragma once
#include <windows.h>
#include <stdint.h>

enum class CaptureStatus {
    SUCCESS = 0,
    DEVICE_BUSY,      // 被腾讯会议/Zoom/OBS等占用
    NO_CAMERA_FOUND,  // 未检测到可用摄像头
    CAPTURE_FAILED,   // 硬件读取异常
    CANCELLED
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

// 单帧抓拍输出：调用方提供 192*192*3 字节缓冲区，函数回填亮度与抓拍时刻。
struct CaptureFrame {
    uint8_t* rgb192 = nullptr;       // 输出缓冲（至少 192*192*3 字节）
    float avg_luma = 0.0f;           // 有效图像区域平均亮度
    unsigned long long tick_ms = 0;  // 该帧获取时刻（GetTickCount64）
};

// 初始化与反初始化（在 Worker Thread 生命周期首尾各调用一次）
bool Camera_InitSubsystem();
void Camera_ShutdownSubsystem();
CaptureStatus Camera_Capture(CaptureFrame* frame, CaptureTransform* transform, HANDLE cancel_event);

// 脉冲式抓拍一帧：打开设备 -> 自适应预热至 AE/AWB 收敛 -> 面积平均缩放并居中填充到 192x192 RGB24 ->
// 立即关闭设备并擦除原始内存。
// out_rgb192 必须是指向至少 192 * 192 * 3 字节的静态缓冲区。
CaptureStatus Camera_CaptureFrame192(uint8_t* out_rgb192, float* out_avg_luma,
                                     CaptureTransform* out_transform);

// 一次设备会话抓拍两帧：打开设备 -> 预热至 AE/AWB 收敛 -> 第 1 帧 ->
// 保持会话 hold_ms（不关闭设备、不重新打开）-> 第 2 帧 -> 关闭设备并擦除原始内存。
// 两帧用于“连续两次证据”确认；hold_ms 为两帧间隔。
CaptureStatus Camera_CapturePair192(CaptureFrame* first, CaptureFrame* second,
                                    CaptureTransform* out_transform, unsigned hold_ms);
