#include "test_framework.h"

#include "overlay_math.h"

#include <vector>

TEST_CASE(OverlayMath_GlowParams_BorderWidth)
{
    const int minW = 16;
    const int maxW = 40;

    CHECK_EQ(OverlayComputeGlowParams(-50.0f, 0.5f, minW, maxW, 175).border_width, 16);
    CHECK_EQ(OverlayComputeGlowParams(0.0f, 0.5f, minW, maxW, 175).border_width, 16);
    CHECK_EQ(OverlayComputeGlowParams(99.9f, 0.5f, minW, maxW, 175).border_width, 16);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.5f, minW, maxW, 175).border_width, 16);
    CHECK_EQ(OverlayComputeGlowParams(115.0f, 0.5f, minW, maxW, 175).border_width, 28);
    CHECK_EQ(OverlayComputeGlowParams(130.0f, 0.5f, minW, maxW, 175).border_width, 40);
    CHECK_EQ(OverlayComputeGlowParams(200.0f, 0.5f, minW, maxW, 175).border_width, 40);

    // max_width below min_width must not shrink the border below min_width.
    CHECK_EQ(OverlayComputeGlowParams(200.0f, 0.5f, 20, 10, 175).border_width, 20);
    // Negative widths are clamped to at least 1 pixel.
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.5f, -5, -1, 175).border_width, 1);
    CHECK_EQ(OverlayComputeGlowParams(130.0f, 0.5f, 0, 0, 175).border_width, 1);
}

TEST_CASE(OverlayMath_GlowParams_Alpha)
{
    // max_alpha = 175 -> min_alpha = max(35, 43) = 43.
    CHECK_EQ(OverlayComputeGlowParams(100.0f, -1.0f, 16, 40, 175).alpha, 43);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.0f, 16, 40, 175).alpha, 43);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.5f, 16, 40, 175).alpha, 109);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 1.0f, 16, 40, 175).alpha, 175);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 2.0f, 16, 40, 175).alpha, 175);

    // max_alpha = 100 -> min_alpha = max(35, 25) = 35.
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.0f, 16, 40, 100).alpha, 35);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.5f, 16, 40, 100).alpha, 67);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 1.0f, 16, 40, 100).alpha, 100);

    // max_alpha below 35 must not make min_alpha exceed max_alpha.
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 0.0f, 16, 40, 20).alpha, 20);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 1.0f, 16, 40, 20).alpha, 20);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 1.0f, 16, 40, 0).alpha, 0);

    // Out-of-range max_alpha is clamped to [0, 255].
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 1.0f, 16, 40, 300).alpha, 255);
    CHECK_EQ(OverlayComputeGlowParams(100.0f, 1.0f, 16, 40, -5).alpha, 0);
}

TEST_CASE(OverlayMath_PremultiplyPixel)
{
    CHECK_EQ(OverlayPremultiplyPixel(235, 45, 45, 255), 0xFFEB2D2Du);
    CHECK_EQ(OverlayPremultiplyPixel(235, 45, 45, 0), 0x00000000u);
    // (200*128+127)/255 = 100, (100*128+127)/255 = 50, (0*128+127)/255 = 0.
    CHECK_EQ(OverlayPremultiplyPixel(200, 100, 0, 128), 0x80643200u);
    CHECK_EQ(OverlayPremultiplyPixel(255, 255, 255, 255), 0xFFFFFFFFu);
}

TEST_CASE(OverlayMath_FillEdgeBands_GradientAndCenter)
{
    const int w = 10;
    const int h = 10;
    const uint8_t r = 235;
    const uint8_t g = 45;
    const uint8_t b = 45;
    const int border = 3;
    const uint8_t edge = 200;

    std::vector<uint32_t> pixels(static_cast<size_t>(w) * h, 0xDEADBEEFu);
    CHECK_TRUE(OverlayFillEdgeBands(pixels.data(), w, h, border, edge, r, g, b, false));

    // Center remains fully transparent.
    CHECK_EQ(pixels[5 * w + 5], 0u);
    CHECK_EQ(pixels[3 * w + 3], 0u);
    CHECK_EQ(pixels[6 * w + 6], 0u);

    auto expected = [&](int distance) -> uint32_t {
        const int alpha = static_cast<int>(edge) * (border - distance) / border;
        return OverlayPremultiplyPixel(r, g, b, static_cast<uint8_t>(alpha));
    };

    // Each edge, first band (alpha = 200).
    CHECK_EQ(pixels[0 * w + 0], expected(0));
    CHECK_EQ(pixels[0 * w + 9], expected(0));
    CHECK_EQ(pixels[9 * w + 0], expected(0));
    CHECK_EQ(pixels[9 * w + 9], expected(0));
    CHECK_EQ(pixels[0 * w + 5], expected(0));
    CHECK_EQ(pixels[9 * w + 5], expected(0));
    CHECK_EQ(pixels[5 * w + 0], expected(0));
    CHECK_EQ(pixels[5 * w + 9], expected(0));

    // Distance 1 -> alpha = 133; distance 2 -> alpha = 66.
    CHECK_EQ(pixels[1 * w + 5], expected(1));
    CHECK_EQ(pixels[8 * w + 5], expected(1));
    CHECK_EQ(pixels[5 * w + 1], expected(1));
    CHECK_EQ(pixels[5 * w + 8], expected(1));
    CHECK_EQ(pixels[1 * w + 1], expected(1));
    CHECK_EQ(pixels[2 * w + 5], expected(2));
    CHECK_EQ(pixels[7 * w + 5], expected(2));
    CHECK_EQ(pixels[5 * w + 2], expected(2));
    CHECK_EQ(pixels[5 * w + 7], expected(2));
}

TEST_CASE(OverlayMath_FillEdgeBands_SolidAndClamping)
{
    const int w = 5;
    const int h = 5;
    std::vector<uint32_t> pixels(static_cast<size_t>(w) * h, 0xFFFFFFFFu);
    CHECK_TRUE(OverlayFillEdgeBands(pixels.data(), w, h, 10, 50, 10, 20, 30, true));

    // Band width is clamped to min(w, h) / 2 = 2.
    const uint32_t solid = OverlayPremultiplyPixel(10, 20, 30, 255);
    CHECK_EQ(pixels[0 * w + 0], solid);
    CHECK_EQ(pixels[0 * w + 4], solid);
    CHECK_EQ(pixels[1 * w + 2], solid);
    CHECK_EQ(pixels[3 * w + 2], solid);
    CHECK_EQ(pixels[2 * w + 0], solid);
    CHECK_EQ(pixels[2 * w + 4], solid);
    CHECK_EQ(pixels[2 * w + 2], 0u);

    // border_width < 1 behaves as 1; edge_alpha 0 produces fully transparent bands.
    std::vector<uint32_t> pixels2(static_cast<size_t>(6) * 6, 0u);
    CHECK_TRUE(OverlayFillEdgeBands(pixels2.data(), 6, 6, 0, 200, 1, 2, 3, false));
    const uint32_t oneBand = OverlayPremultiplyPixel(1, 2, 3, 200);
    CHECK_EQ(pixels2[0 * 6 + 3], oneBand);
    CHECK_EQ(pixels2[3 * 6 + 0], oneBand);
    CHECK_EQ(pixels2[3 * 6 + 5], oneBand);
    CHECK_EQ(pixels2[5 * 6 + 3], oneBand);
    CHECK_EQ(pixels2[3 * 6 + 3], 0u);

    std::vector<uint32_t> pixels3(static_cast<size_t>(6) * 6, 0xFFFFFFFFu);
    CHECK_TRUE(OverlayFillEdgeBands(pixels3.data(), 6, 6, 2, 0, 235, 45, 45, false));
    for (uint32_t value : pixels3) {
        CHECK_EQ(value, 0u);
    }

    // Negative border_width is treated as 1.
    std::vector<uint32_t> pixels4(static_cast<size_t>(4) * 4, 0u);
    CHECK_TRUE(OverlayFillEdgeBands(pixels4.data(), 4, 4, -3, 255, 7, 8, 9, false));
    CHECK_EQ(pixels4[0 * 4 + 2], OverlayPremultiplyPixel(7, 8, 9, 255));
    CHECK_EQ(pixels4[2 * 4 + 2], 0u);
}

TEST_CASE(OverlayMath_FillEdgeBands_EdgeCases)
{
    uint32_t pixel = 0x12345678u;
    CHECK_FALSE(OverlayFillEdgeBands(nullptr, 4, 4, 2, 255, 1, 2, 3, false));
    CHECK_FALSE(OverlayFillEdgeBands(&pixel, 0, 4, 2, 255, 1, 2, 3, false));
    CHECK_FALSE(OverlayFillEdgeBands(&pixel, 4, 0, 2, 255, 1, 2, 3, false));
    CHECK_FALSE(OverlayFillEdgeBands(&pixel, -4, 4, 2, 255, 1, 2, 3, false));

    // 1x1 window: maxBand clamps to 0, buffer is cleared, still reports success.
    pixel = 0x12345678u;
    CHECK_TRUE(OverlayFillEdgeBands(&pixel, 1, 1, 3, 255, 1, 2, 3, false));
    CHECK_EQ(pixel, 0u);

    // 2x2 window with border 1 covers the whole perimeter.
    std::vector<uint32_t> small(4, 0u);
    CHECK_TRUE(OverlayFillEdgeBands(small.data(), 2, 2, 1, 255, 4, 5, 6, true));
    const uint32_t expected = OverlayPremultiplyPixel(4, 5, 6, 255);
    for (uint32_t value : small) {
        CHECK_EQ(value, expected);
    }
}

TEST_CASE(OverlayMath_ReminderPolicy)
{
    // Diagnostic tests always show, even when paused/suspended/meeting/fullscreen.
    CHECK_TRUE(OverlayShouldShowReminder(0.0f, true, false, true, true, true, true));
    CHECK_TRUE(OverlayShouldShowReminder(0.0f, false, true, true, true, true, true));

    // Normal reminder requires score >= 100 and no suppression.
    CHECK_FALSE(OverlayShouldShowReminder(99.9f, false, false, false, false, false, false));
    CHECK_TRUE(OverlayShouldShowReminder(100.0f, false, false, false, false, false, false));
    CHECK_TRUE(OverlayShouldShowReminder(150.0f, false, false, false, false, false, false));

    CHECK_FALSE(OverlayShouldShowReminder(150.0f, false, false, true, false, false, false));
    CHECK_FALSE(OverlayShouldShowReminder(150.0f, false, false, false, true, false, false));
    CHECK_FALSE(OverlayShouldShowReminder(150.0f, false, false, false, false, true, false));
    CHECK_FALSE(OverlayShouldShowReminder(150.0f, false, false, false, false, false, true));
}
