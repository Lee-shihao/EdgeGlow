#include "video_convert.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace {

inline uint8_t clamp_byte(int value)
{
    if (value < 0) {
        return 0;
    }
    if (255 < value) {
        return 255;
    }
    return static_cast<uint8_t>(value);
}

inline void yuv_to_rgb(int y, int u, int v, uint8_t* out)
{
    const int c = y - 16;
    const int d = u - 128;
    const int e = v - 128;
    const int r = (298 * c + 409 * e + 128) >> 8;
    const int g = (298 * c - 100 * d - 208 * e + 128) >> 8;
    const int b = (298 * c + 516 * d + 128) >> 8;
    out[0] = clamp_byte(r);
    out[1] = clamp_byte(g);
    out[2] = clamp_byte(b);
}

} // namespace

bool ConvertVideoFrameToRgb24(const uint8_t* data, uint32_t width, uint32_t height,
                              int32_t stride, VideoPixelFormat format,
                              std::vector<uint8_t>& out_rgb24)
{
    if (data == nullptr || width == 0 || height == 0) {
        return false;
    }

    const int64_t abs_stride = stride >= 0 ? static_cast<int64_t>(stride)
                                           : -static_cast<int64_t>(stride);
    if (abs_stride <= 0) {
        return false;
    }

    const size_t w = static_cast<size_t>(width);
    const size_t h = static_cast<size_t>(height);
    const size_t row_bytes = w * 3;

    auto row_ptr = [&](size_t y) -> const uint8_t* {
        if (stride < 0) {
            return data + (h - 1 - y) * static_cast<size_t>(abs_stride);
        }
        return data + y * static_cast<size_t>(abs_stride);
    };

    switch (format) {
    case VideoPixelFormat::Rgb24: {
        if (abs_stride < static_cast<int64_t>(w) * 3) {
            return false;
        }
        out_rgb24.resize(row_bytes * h);
        for (size_t y = 0; y < h; ++y) {
            const uint8_t* row = row_ptr(y);
            uint8_t* dst = out_rgb24.data() + y * row_bytes;
            for (size_t x = 0; x < w; ++x) {
                const uint8_t* src = row + x * 3;
                dst[x * 3 + 0] = src[2];
                dst[x * 3 + 1] = src[1];
                dst[x * 3 + 2] = src[0];
            }
        }
        return true;
    }
    case VideoPixelFormat::Rgb32: {
        if (abs_stride < static_cast<int64_t>(w) * 4) {
            return false;
        }
        out_rgb24.resize(row_bytes * h);
        for (size_t y = 0; y < h; ++y) {
            const uint8_t* row = row_ptr(y);
            uint8_t* dst = out_rgb24.data() + y * row_bytes;
            for (size_t x = 0; x < w; ++x) {
                const uint8_t* src = row + x * 4;
                dst[x * 3 + 0] = src[2];
                dst[x * 3 + 1] = src[1];
                dst[x * 3 + 2] = src[0];
            }
        }
        return true;
    }
    case VideoPixelFormat::Yuy2: {
        if ((width & 1u) != 0u || abs_stride < static_cast<int64_t>(w) * 2) {
            return false;
        }
        out_rgb24.resize(row_bytes * h);
        for (size_t y = 0; y < h; ++y) {
            const uint8_t* row = row_ptr(y);
            uint8_t* dst = out_rgb24.data() + y * row_bytes;
            for (size_t x = 0; x < w; x += 2) {
                const size_t offset = x * 2;
                const int y0 = row[offset + 0];
                const int u = row[offset + 1];
                const int y1 = row[offset + 2];
                const int v = row[offset + 3];
                yuv_to_rgb(y0, u, v, dst + x * 3);
                yuv_to_rgb(y1, u, v, dst + (x + 1) * 3);
            }
        }
        return true;
    }
    case VideoPixelFormat::Nv12: {
        if ((width & 1u) != 0u || (height & 1u) != 0u ||
            abs_stride < static_cast<int64_t>(w)) {
            return false;
        }
        out_rgb24.resize(row_bytes * h);
        const uint8_t* uv_plane = data + static_cast<size_t>(abs_stride) * h;
        const size_t uv_rows = h / 2;
        for (size_t y = 0; y < h; ++y) {
            const uint8_t* y_row = row_ptr(y);
            const size_t uv_row_index = (stride < 0)
                                            ? (uv_rows - 1 - y / 2)
                                            : (y / 2);
            const uint8_t* uv_row = uv_plane + uv_row_index * static_cast<size_t>(abs_stride);
            uint8_t* dst = out_rgb24.data() + y * row_bytes;
            for (size_t x = 0; x < w; ++x) {
                const size_t uv_index = (x / 2) * 2;
                yuv_to_rgb(y_row[x], uv_row[uv_index], uv_row[uv_index + 1], dst + x * 3);
            }
        }
        return true;
    }
    default:
        return false;
    }
}
