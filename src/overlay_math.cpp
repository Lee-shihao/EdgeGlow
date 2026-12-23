#include "overlay_math.h"

#include <algorithm>
#include <cstring>

OverlayGlowParams OverlayComputeGlowParams(float score, float breath_phase,
                                           int min_width, int max_width, int max_alpha)
{
    if (max_width < min_width) {
        max_width = min_width;
    }
    if (max_alpha < 0) {
        max_alpha = 0;
    } else if (max_alpha > 255) {
        max_alpha = 255;
    }

    const float extra = std::clamp((score - 100.0f) / 30.0f, 0.0f, 1.0f);
    int border = min_width + static_cast<int>(
                                  static_cast<float>(max_width - min_width) * extra);
    if (border < 1) {
        border = 1;
    }

    // 呼吸谷值不低于峰值的 1/2 且至少 70，保证整个周期都清晰可见，同时保留明显起伏。
    int min_alpha = std::max(70, max_alpha / 2);
    if (min_alpha > max_alpha) {
        min_alpha = max_alpha;
    }
    const float phase = std::clamp(breath_phase, 0.0f, 1.0f);
    const int alpha = min_alpha + static_cast<int>(
                                      static_cast<float>(max_alpha - min_alpha) * phase);

    OverlayGlowParams params;
    params.border_width = border;
    params.alpha = static_cast<uint8_t>(alpha);
    return params;
}

uint32_t OverlayPremultiplyPixel(uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
    const uint32_t pg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
    const uint32_t pb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
    return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
}

bool OverlayFillEdgeBands(uint32_t* pixels, int width, int height, int border_width,
                          uint8_t edge_alpha, uint8_t r, uint8_t g, uint8_t b,
                          bool solid)
{
    if (pixels == nullptr || width <= 0 || height <= 0) {
        return false;
    }

    const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height);
    memset(pixels, 0, total * sizeof(uint32_t));

    if (border_width < 1) {
        border_width = 1;
    }
    const int max_band = std::min(border_width, std::min(width, height) / 2);
    if (max_band <= 0) {
        return true;
    }

    const uint32_t solid_pixel = OverlayPremultiplyPixel(r, g, b, 255);
    auto band_pixel = [&](int distance) -> uint32_t {
        if (solid) {
            return solid_pixel;
        }
        // max_band >= 1 且 0 <= distance < max_band，因此 alpha 必然落在 [0, 255]。
        const int alpha = static_cast<int>(edge_alpha) * (max_band - distance) / max_band;
        return OverlayPremultiplyPixel(r, g, b, static_cast<uint8_t>(alpha));
    };

    // 顶部边缘带
    for (int y = 0; y < max_band; ++y) {
        const uint32_t pixel = band_pixel(y);
        const int x_start = y;
        const int x_end = width - y;
        uint32_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = x_start; x < x_end; ++x) {
            row[x] = pixel;
        }
    }

    // 底部边缘带
    for (int d = 0; d < max_band; ++d) {
        const int y = height - 1 - d;
        const uint32_t pixel = band_pixel(d);
        const int x_start = d;
        const int x_end = width - d;
        uint32_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(width);
        for (int x = x_start; x < x_end; ++x) {
            row[x] = pixel;
        }
    }

    // 左侧边缘带
    for (int x = 0; x < max_band; ++x) {
        const uint32_t pixel = band_pixel(x);
        const int y_start = x;
        const int y_end = height - x;
        for (int y = y_start; y < y_end; ++y) {
            pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + x] = pixel;
        }
    }

    // 右侧边缘带
    for (int d = 0; d < max_band; ++d) {
        const int x = width - 1 - d;
        const uint32_t pixel = band_pixel(d);
        const int y_start = d;
        const int y_end = height - d;
        for (int y = y_start; y < y_end; ++y) {
            pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + x] = pixel;
        }
    }
    return true;
}

bool OverlayShouldShowReminder(float score, bool test_glow, bool test_solid,
                               bool user_paused, bool system_suspended,
                               bool meeting_busy, bool fullscreen_blocked)
{
    if (test_glow || test_solid) {
        return true;
    }
    if (user_paused || system_suspended || meeting_busy) {
        return false;
    }
    if (score < 100.0f) {
        return false;
    }
    if (fullscreen_blocked) {
        return false;
    }
    return true;
}
