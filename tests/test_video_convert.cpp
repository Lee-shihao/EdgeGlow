#include "test_framework.h"

#include "video_convert.h"

#include <cstring>
#include <vector>

namespace {

uint8_t ClampRef(int value)
{
    if (value < 0) return 0;
    if (value > 255) return 255;
    return static_cast<uint8_t>(value);
}

void RefYuv(int y, int u, int v, uint8_t out[3])
{
    const int c = y - 16;
    const int d = u - 128;
    const int e = v - 128;
    out[0] = ClampRef((298 * c + 409 * e + 128) >> 8);
    out[1] = ClampRef((298 * c - 100 * d - 208 * e + 128) >> 8);
    out[2] = ClampRef((298 * c + 516 * d + 128) >> 8);
}

void ExpectPixel(const std::vector<uint8_t>& rgb, uint32_t width, uint32_t x, uint32_t y,
                 uint8_t r, uint8_t g, uint8_t b)
{
    const size_t index = (static_cast<size_t>(y) * width + x) * 3;
    CHECK_EQ((int)rgb[index + 0], (int)r);
    CHECK_EQ((int)rgb[index + 1], (int)g);
    CHECK_EQ((int)rgb[index + 2], (int)b);
}

} // namespace

TEST_CASE(VideoConvert_Rgb24_TopDownBgrSwap)
{
    const uint8_t data[] = {
        10, 20, 30, 40, 50, 60,
        70, 80, 90, 100, 110, 120,
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(data, 2, 2, 6, VideoPixelFormat::Rgb24, out));
    CHECK_EQ(out.size(), static_cast<size_t>(12));
    ExpectPixel(out, 2, 0, 0, 30, 20, 10);
    ExpectPixel(out, 2, 1, 0, 60, 50, 40);
    ExpectPixel(out, 2, 0, 1, 90, 80, 70);
    ExpectPixel(out, 2, 1, 1, 120, 110, 100);
}

TEST_CASE(VideoConvert_Rgb24_PaddedStrideAndValidation)
{
    const uint8_t data[] = {
        10, 20, 30, 40, 50, 60, 0xEE, 0xEE,
        70, 80, 90, 100, 110, 120, 0xDD, 0xDD,
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(data, 2, 2, 8, VideoPixelFormat::Rgb24, out));
    ExpectPixel(out, 2, 0, 0, 30, 20, 10);
    ExpectPixel(out, 2, 1, 0, 60, 50, 40);
    ExpectPixel(out, 2, 0, 1, 90, 80, 70);
    ExpectPixel(out, 2, 1, 1, 120, 110, 100);

    // Stride smaller than width * 3 must be rejected.
    CHECK_FALSE(ConvertVideoFrameToRgb24(data, 2, 2, 5, VideoPixelFormat::Rgb24, out));
}

TEST_CASE(VideoConvert_Rgb24_NegativeStride)
{
    // Negative stride means the first block in memory is the bottom row.
    const uint8_t data[] = {
        1, 2, 3, 4, 5, 6,
        7, 8, 9, 10, 11, 12,
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(data, 2, 2, -6, VideoPixelFormat::Rgb24, out));
    ExpectPixel(out, 2, 0, 0, 9, 8, 7);
    ExpectPixel(out, 2, 1, 0, 12, 11, 10);
    ExpectPixel(out, 2, 0, 1, 3, 2, 1);
    ExpectPixel(out, 2, 1, 1, 6, 5, 4);
}

TEST_CASE(VideoConvert_Rgb32_PaddingAndNegativeStride)
{
    const uint8_t topDown[] = {
        10, 20, 30, 0xFF, 40, 50, 60, 0x00, 0, 0, 0, 0,
        70, 80, 90, 0x00, 100, 110, 120, 0xFF, 0, 0, 0, 0,
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(topDown, 2, 2, 12, VideoPixelFormat::Rgb32, out));
    ExpectPixel(out, 2, 0, 0, 30, 20, 10);
    ExpectPixel(out, 2, 1, 0, 60, 50, 40);
    ExpectPixel(out, 2, 0, 1, 90, 80, 70);
    ExpectPixel(out, 2, 1, 1, 120, 110, 100);

    // Negative stride flips rows.
    const uint8_t bottomUp[] = {
        70, 80, 90, 0x00, 100, 110, 120, 0xFF, 0, 0, 0, 0,
        10, 20, 30, 0xFF, 40, 50, 60, 0x00, 0, 0, 0, 0,
    };
    CHECK_TRUE(ConvertVideoFrameToRgb24(bottomUp, 2, 2, -12, VideoPixelFormat::Rgb32, out));
    ExpectPixel(out, 2, 0, 0, 30, 20, 10);
    ExpectPixel(out, 2, 1, 0, 60, 50, 40);
    ExpectPixel(out, 2, 0, 1, 90, 80, 70);
    ExpectPixel(out, 2, 1, 1, 120, 110, 100);

    CHECK_FALSE(ConvertVideoFrameToRgb24(topDown, 2, 2, 7, VideoPixelFormat::Rgb32, out));

    // Exact minimal stride (width * 4) must be accepted.
    const uint8_t exact[] = {10, 20, 30, 0, 40, 50, 60, 0};
    CHECK_TRUE(ConvertVideoFrameToRgb24(exact, 2, 1, 8, VideoPixelFormat::Rgb32, out));
    ExpectPixel(out, 2, 0, 0, 30, 20, 10);
    ExpectPixel(out, 2, 1, 0, 60, 50, 40);
}

TEST_CASE(VideoConvert_Yuy2_WhiteBlackAndClamp)
{
    const uint8_t row[] = {235, 128, 16, 128};
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(row, 2, 1, 4, VideoPixelFormat::Yuy2, out));
    CHECK_EQ(out.size(), static_cast<size_t>(6));
    ExpectPixel(out, 2, 0, 0, 255, 255, 255);
    ExpectPixel(out, 2, 1, 0, 0, 0, 0);

    // Saturated chroma exercises clipping to [0, 255].
    const uint8_t saturated[] = {128, 0, 128, 0};
    CHECK_TRUE(ConvertVideoFrameToRgb24(saturated, 2, 1, 4, VideoPixelFormat::Yuy2, out));
    ExpectPixel(out, 2, 0, 0, 0, 255, 0);
    ExpectPixel(out, 2, 1, 0, 0, 255, 0);

    const uint8_t magenta[] = {128, 255, 128, 255};
    CHECK_TRUE(ConvertVideoFrameToRgb24(magenta, 2, 1, 4, VideoPixelFormat::Yuy2, out));
    uint8_t expected[3] = {};
    RefYuv(128, 255, 255, expected);
    ExpectPixel(out, 2, 0, 0, expected[0], expected[1], expected[2]);

    // Y=128, U=136, V=128 produces blue=147 with the BT.601 516 coefficient.
    const uint8_t blueCase[] = {128, 136, 128, 128};
    CHECK_TRUE(ConvertVideoFrameToRgb24(blueCase, 2, 1, 4, VideoPixelFormat::Yuy2, out));
    uint8_t expectedBlue[3] = {};
    RefYuv(128, 136, 128, expectedBlue);
    CHECK_EQ((int)expectedBlue[2], 147);
    ExpectPixel(out, 2, 0, 0, expectedBlue[0], expectedBlue[1], expectedBlue[2]);
    ExpectPixel(out, 2, 1, 0, expectedBlue[0], expectedBlue[1], expectedBlue[2]);
}

TEST_CASE(VideoConvert_Yuy2_MultiplePairsAndNegativeStride)
{
    const uint8_t row[] = {
        235, 128, 16, 128, // white, black
        128, 0, 128, 0,    // two saturated pixels
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(row, 4, 1, 8, VideoPixelFormat::Yuy2, out));
    uint8_t white[3] = {};
    RefYuv(235, 128, 128, white);
    uint8_t black[3] = {};
    RefYuv(16, 128, 128, black);
    uint8_t color[3] = {};
    RefYuv(128, 0, 0, color);
    ExpectPixel(out, 4, 0, 0, white[0], white[1], white[2]);
    ExpectPixel(out, 4, 1, 0, black[0], black[1], black[2]);
    ExpectPixel(out, 4, 2, 0, color[0], color[1], color[2]);
    ExpectPixel(out, 4, 3, 0, color[0], color[1], color[2]);

    // 2x2 negative stride: first 4 bytes are the bottom row.
    const uint8_t bottomUp[] = {
        128, 0, 128, 0,   // bottom row (color)
        235, 128, 16, 128 // top row (white, black)
    };
    CHECK_TRUE(ConvertVideoFrameToRgb24(bottomUp, 2, 2, -4, VideoPixelFormat::Yuy2, out));
    ExpectPixel(out, 2, 0, 0, 255, 255, 255);
    ExpectPixel(out, 2, 1, 0, 0, 0, 0);
    ExpectPixel(out, 2, 0, 1, color[0], color[1], color[2]);
    ExpectPixel(out, 2, 1, 1, color[0], color[1], color[2]);

    // Odd widths and short strides are invalid for packed 4:2:2.
    CHECK_FALSE(ConvertVideoFrameToRgb24(row, 3, 1, 8, VideoPixelFormat::Yuy2, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(row, 4, 1, 7, VideoPixelFormat::Yuy2, out));
}

TEST_CASE(VideoConvert_Nv12_BasicAndReferenceMatch)
{
    const uint8_t data[] = {
        16, 128, 235, 128, // Y row 0
        128, 16, 128, 235, // Y row 1
        128, 128, 0, 0     // UV row: (U0,V0)=(128,128), (U1,V1)=(0,0)
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(data, 4, 2, 4, VideoPixelFormat::Nv12, out));
    CHECK_EQ(out.size(), static_cast<size_t>(24));

    const uint8_t yValues[2][4] = {{16, 128, 235, 128}, {128, 16, 128, 235}};
    for (uint32_t y = 0; y < 2; ++y) {
        for (uint32_t x = 0; x < 4; ++x) {
            const int u = (x < 2) ? 128 : 0;
            const int v = (x < 2) ? 128 : 0;
            uint8_t expected[3] = {};
            RefYuv(yValues[y][x], u, v, expected);
            ExpectPixel(out, 4, x, y, expected[0], expected[1], expected[2]);
        }
    }
}

TEST_CASE(VideoConvert_Nv12_NegativeStrideAndValidation)
{
    // width 2, height 4, stride -2: Y plane stored bottom-up, UV rows follow.
    const uint8_t data[] = {
        16, 16,   // memory Y row 0 -> bottom output row (y=3)
        128, 128, // memory Y row 1 -> y=2
        200, 200, // memory Y row 2 -> y=1
        235, 235, // memory Y row 3 -> top output row (y=0)
        0, 0,     // memory UV row 0 -> y in {2,3}
        255, 255  // memory UV row 1 -> y in {0,1}
    };
    std::vector<uint8_t> out;
    CHECK_TRUE(ConvertVideoFrameToRgb24(data, 2, 4, -2, VideoPixelFormat::Nv12, out));

    const uint8_t yOrder[4] = {235, 200, 128, 16};
    for (uint32_t y = 0; y < 4; ++y) {
        const int u = (y < 2) ? 255 : 0;
        const int v = (y < 2) ? 255 : 0;
        uint8_t expected[3] = {};
        RefYuv(yOrder[y], u, v, expected);
        ExpectPixel(out, 2, 0, y, expected[0], expected[1], expected[2]);
        ExpectPixel(out, 2, 1, y, expected[0], expected[1], expected[2]);
    }

    // NV12 requires even width and height, and enough stride.
    CHECK_FALSE(ConvertVideoFrameToRgb24(data, 3, 2, 4, VideoPixelFormat::Nv12, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(data, 2, 3, 2, VideoPixelFormat::Nv12, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(data, 2, 4, 1, VideoPixelFormat::Nv12, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(data, 2, 4, 0, VideoPixelFormat::Nv12, out));
}

TEST_CASE(VideoConvert_RejectsInvalidArguments)
{
    uint8_t byte = 0;
    std::vector<uint8_t> out;
    CHECK_FALSE(ConvertVideoFrameToRgb24(nullptr, 2, 2, 6, VideoPixelFormat::Rgb24, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(&byte, 0, 2, 6, VideoPixelFormat::Rgb24, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(&byte, 2, 0, 6, VideoPixelFormat::Rgb24, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(&byte, 2, 2, 0, VideoPixelFormat::Rgb24, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(&byte, 2, 2, 6, VideoPixelFormat::Unknown, out));
    CHECK_FALSE(ConvertVideoFrameToRgb24(&byte, 2, 2, 6,
                                         static_cast<VideoPixelFormat>(99), out));
}
