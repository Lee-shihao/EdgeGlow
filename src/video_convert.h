#pragma once

#include <stdint.h>

#include <vector>

enum class VideoPixelFormat {
    Unknown = 0,
    Rgb24,
    Rgb32,
    Yuy2,
    Nv12
};

// 将原始摄像头帧（RGB24/RGB32/YUY2/NV12）转换为自上而下的紧密 RGB24。
// stride 可为负（Bottom-Up）；参数非法、stride 不足以容纳一行或格式不支持时返回 false。
bool ConvertVideoFrameToRgb24(const uint8_t* data, uint32_t width, uint32_t height,
                              int32_t stride, VideoPixelFormat format,
                              std::vector<uint8_t>& out_rgb24);
