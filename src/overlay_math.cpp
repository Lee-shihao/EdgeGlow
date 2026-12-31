#include "overlay_math.h"

#include <algorithm>
#include <cmath>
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

    // 谷值保持柔和，避免原来的高不透明度常亮边框。
    int min_alpha = max_alpha / 4;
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
        const float falloff = static_cast<float>(max_band - distance) / max_band;
        const int alpha = static_cast<int>(edge_alpha * falloff * falloff);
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

bool OverlayFillEdgeStrip(uint32_t* pixels, int width, int height, OverlayEdge edge,
                          int border_width, uint8_t edge_alpha,
                          uint8_t r, uint8_t g, uint8_t b, bool solid)
{
    if (pixels == nullptr || width <= 0 || height <= 0) {
        return false;
    }
    const size_t total = static_cast<size_t>(width) * static_cast<size_t>(height);
    memset(pixels, 0, total * sizeof(uint32_t));
    if (border_width < 1) {
        border_width = 1;
    }
    const int thickness = (edge == OverlayEdge::Top || edge == OverlayEdge::Bottom)
                              ? height : width;
    const int band = std::min(border_width, thickness);
    if (band <= 0) {
        return true;
    }
    const uint32_t solid_pixel = OverlayPremultiplyPixel(r, g, b, 255);
    auto band_pixel = [&](int distance) -> uint32_t {
        if (solid) {
            return solid_pixel;
        }
        const float falloff = static_cast<float>(band - distance) / static_cast<float>(band);
        const int alpha = static_cast<int>(static_cast<float>(edge_alpha) * falloff + 0.5f);
        return OverlayPremultiplyPixel(r, g, b, static_cast<uint8_t>(alpha));
    };
    switch (edge) {
    case OverlayEdge::Top:
        for (int y = 0; y < band; ++y) {
            const uint32_t pixel = band_pixel(y);
            uint32_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(width);
            for (int x = 0; x < width; ++x) {
                row[x] = pixel;
            }
        }
        break;
    case OverlayEdge::Bottom:
        for (int d = 0; d < band; ++d) {
            const int y = height - 1 - d;
            const uint32_t pixel = band_pixel(d);
            uint32_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(width);
            for (int x = 0; x < width; ++x) {
                row[x] = pixel;
            }
        }
        break;
    case OverlayEdge::Left:
        for (int x = 0; x < band; ++x) {
            const uint32_t pixel = band_pixel(x);
            for (int y = 0; y < height; ++y) {
                pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + x] = pixel;
            }
        }
        break;
    case OverlayEdge::Right:
        for (int d = 0; d < band; ++d) {
            const int x = width - 1 - d;
            const uint32_t pixel = band_pixel(d);
            for (int y = 0; y < height; ++y) {
                pixels[static_cast<size_t>(y) * static_cast<size_t>(width) + x] = pixel;
            }
        }
        break;
    }
    return true;
}

float OverlayBreathPhase(double elapsed_sec)
{
    if (!std::isfinite(elapsed_sec) || elapsed_sec < 0.0) return 0.0f;
    return static_cast<float>((1.0 - std::cos(6.283185307179586 * elapsed_sec / 8.0)) * 0.5);
}

namespace {

float SmoothStep01(double value)
{
    const double clamped = std::clamp(value, 0.0, 1.0);
    return static_cast<float>(clamped * clamped * (3.0 - 2.0 * clamped));
}

} // namespace

float OverlayShortReminderEnvelope(double elapsed_sec)
{
    if (!std::isfinite(elapsed_sec) || elapsed_sec < 0.0) return 0.0f;
    const double duration = EG_GLOW_PREVIEW_MS / 1000.0;
    if (elapsed_sec >= duration) return 0.0f;
    const double linear = std::min({1.0, elapsed_sec / 2.0, (duration - elapsed_sec) / 2.0});
    return SmoothStep01(linear);
}

float OverlayWorkReminderEnvelope(double elapsed_sec)
{
    if (!std::isfinite(elapsed_sec) || elapsed_sec < 0.0) return 0.0f;
    constexpr double kIntervalSec = 120.0;
    constexpr double kWaveSec = 20.0;
    constexpr double kPulseSec = 6.0;
    constexpr double kFadeSec = 2.0;
    constexpr double kPulsePeriodSec = 2.0;
    constexpr double kBase = 0.45;
    const double waveIndex = std::floor(elapsed_sec / kIntervalSec);
    const double level = waveIndex >= 2.0 ? 1.0 : (waveIndex >= 1.0 ? 0.9 : 0.8);
    const double t = std::fmod(elapsed_sec, kIntervalSec);
    if (t >= kWaveSec) return 0.0f;
    double envelope = 0.0;
    if (t < kPulseSec) {
        const double phase = 0.5 * (1.0 - std::cos(6.283185307179586 * t / kPulsePeriodSec));
        envelope = kBase + (1.0 - kBase) * phase;
    } else if (t >= kWaveSec - kFadeSec) {
        envelope = kBase * SmoothStep01((kWaveSec - t) / kFadeSec);
    } else {
        envelope = kBase;
    }
    return static_cast<float>(std::clamp(envelope * level, 0.0, 1.0));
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
