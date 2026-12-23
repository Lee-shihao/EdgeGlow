#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>

// 摄像头冷启动自适应预热参数：等待 AE/AWB 收敛，且保证有界不卡死。
namespace CameraWarmup {

constexpr int kMinFrames = 3;             // 至少读取帧数，保证传感器启动完成
constexpr int kMaxFrames = 10;            // 最多读取帧数上限
constexpr uint32_t kMaxMs = 600;          // 预热阶段最大耗时（ms）
constexpr int kStableStreakRequired = 2;  // 需要连续稳定的变化次数
constexpr float kLumaStableDelta = 2.0f;  // 相邻帧平均亮度稳定阈值（0~255）
constexpr float kColorStableDelta = 2.5f; // 相邻帧 RGB 均值稳定阈值（0~255）
constexpr int kGrid = 16;                 // 签名采样网格边长

struct FrameSignature {
    float luma = 0.0f;
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

// 在紧密 RGB24 画面上按 kGrid×kGrid 网格采样，O(kGrid²) 得到亮度与色度均值。
inline FrameSignature ComputeSignature(const uint8_t* rgb, int width, int height)
{
    FrameSignature sig;
    if (rgb == nullptr || width <= 0 || height <= 0) {
        return sig;
    }
    double sumLuma = 0.0, sumR = 0.0, sumG = 0.0, sumB = 0.0;
    const size_t stride = static_cast<size_t>(width) * 3;
    for (int gy = 0; gy < kGrid; ++gy) {
        const int y = static_cast<int>((gy + 0.5) * height / kGrid);
        const uint8_t* row = rgb + static_cast<size_t>(y) * stride;
        for (int gx = 0; gx < kGrid; ++gx) {
            const int x = static_cast<int>((gx + 0.5) * width / kGrid);
            const uint8_t* p = row + static_cast<size_t>(x) * 3;
            sumR += p[0];
            sumG += p[1];
            sumB += p[2];
            sumLuma += 0.299 * p[0] + 0.587 * p[1] + 0.114 * p[2];
        }
    }
    const double n = static_cast<double>(kGrid * kGrid);
    sig.r = static_cast<float>(sumR / n);
    sig.g = static_cast<float>(sumG / n);
    sig.b = static_cast<float>(sumB / n);
    sig.luma = static_cast<float>(sumLuma / n);
    return sig;
}

inline bool IsStable(const FrameSignature& a, const FrameSignature& b)
{
    return std::fabs(a.luma - b.luma) <= kLumaStableDelta &&
           std::fabs(a.r - b.r) <= kColorStableDelta &&
           std::fabs(a.g - b.g) <= kColorStableDelta &&
           std::fabs(a.b - b.b) <= kColorStableDelta;
}

// 由帧序列驱动收敛判定；返回是否在第 frameIdx 帧（从 1 计）收敛。
inline bool ShouldConverge(bool hasPrev, const FrameSignature& prev,
                           const FrameSignature& cur, int frameIdx, int stableStreak)
{
    const int streak = (hasPrev && IsStable(prev, cur)) ? stableStreak + 1 : 0;
    return frameIdx >= kMinFrames && streak >= kStableStreakRequired;
}

} // namespace CameraWarmup
