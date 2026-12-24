#include "test_framework.h"

#include "camera_warmup.h"
#include "sample_policy.h"
#include "test_helpers.h"

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "../third_party/stb_image_resize2.h"

#include <cmath>
#include <vector>

namespace {

std::vector<uint8_t> MakeSolidRgb(int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    std::vector<uint8_t> rgb(static_cast<size_t>(w) * h * 3);
    for (int i = 0; i < w * h; ++i) {
        rgb[i * 3 + 0] = r;
        rgb[i * 3 + 1] = g;
        rgb[i * 3 + 2] = b;
    }
    return rgb;
}

CameraWarmup::FrameSignature UniformSignature(int w, int h, uint8_t r, uint8_t g, uint8_t b)
{
    const auto rgb = MakeSolidRgb(w, h, r, g, b);
    return CameraWarmup::ComputeSignature(rgb.data(), w, h);
}

} // namespace

TEST_CASE(StbArea_UniformColorPreserved)
{
    auto src = MakeSolidRgb(64, 48, 123, 45, 200);
    std::vector<uint8_t> dst(static_cast<size_t>(16) * 12 * 3, 0);
    CHECK_EQ(stbir_resize_uint8_area(src.data(), 64, 48, 0,
                                     dst.data(), 16, 12, 0, STBIR_RGB), 1);
    for (size_t i = 0; i < dst.size(); ++i) {
        const size_t c = i % 3;
        const uint8_t expected = (c == 0) ? 123 : (c == 1 ? 45 : 200);
        CHECK_EQ((int)dst[i], (int)expected);
    }
}

TEST_CASE(StbArea_CheckerboardNoAliasing)
{
    // 高频黑白棋盘 8x8 缩到 4x4：面积平均应收敛到中灰（每 2x2 含 2 黑 2 白），
    // 而双线性点采样会随相位得到 0 或 255 的混叠结果。
    const int w = 8, h = 8;
    std::vector<uint8_t> src(static_cast<size_t>(w) * h * 3);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            const uint8_t v = ((x + y) % 2 == 0) ? 0 : 255;
            const size_t idx = (static_cast<size_t>(y) * w + x) * 3;
            src[idx] = src[idx + 1] = src[idx + 2] = v;
        }
    }
    std::vector<uint8_t> dst(static_cast<size_t>(4) * 4 * 3, 0);
    CHECK_EQ(stbir_resize_uint8_area(src.data(), w, h, 0,
                                     dst.data(), 4, 4, 0, STBIR_RGB), 1);
    for (size_t i = 0; i < dst.size(); ++i) {
        CHECK_NEAR((int)dst[i], 128, 1);
    }
}

TEST_CASE(StbArea_ExactBoxAverageAndStride)
{
    // 4x1 像素 [0,100,200,255] 缩到 2x1：精确面积平均为 50 与 227.5->228。
    const uint8_t src[] = {0, 0, 0,  100, 100, 100,  200, 200, 200,  255, 255, 255};
    uint8_t dst[2 * 6] = {}; // 输出 stride = 12（模拟 letterbox 行距大于行宽）
    CHECK_EQ(stbir_resize_uint8_area(src, 4, 1, 0, dst, 2, 1, 12, STBIR_RGB), 1);
    CHECK_EQ((int)dst[0], 50);
    CHECK_EQ((int)dst[1], 50);
    CHECK_EQ((int)dst[2], 50);
    CHECK_EQ((int)dst[3], 228);
    CHECK_EQ((int)dst[4], 228);
    CHECK_EQ((int)dst[5], 228);
    CHECK_EQ((int)dst[6], 0); // 行尾 padding 未被写入
}

TEST_CASE(StbArea_UpscaleBilinearAndValidation)
{
    auto src = MakeSolidRgb(4, 4, 60, 120, 180);
    std::vector<uint8_t> dst(static_cast<size_t>(8) * 8 * 3, 0);
    CHECK_EQ(stbir_resize_uint8_area(src.data(), 4, 4, 0,
                                     dst.data(), 8, 8, 0, STBIR_RGB), 1);
    CHECK_EQ((int)dst[0], 60);
    CHECK_EQ((int)dst[1], 120);
    CHECK_EQ((int)dst[2], 180);

    CHECK_EQ(stbir_resize_uint8_area(nullptr, 4, 4, 0, dst.data(), 8, 8, 0, STBIR_RGB), 0);
    CHECK_EQ(stbir_resize_uint8_area(src.data(), 0, 4, 0, dst.data(), 8, 8, 0, STBIR_RGB), 0);
    CHECK_EQ(stbir_resize_uint8_area(src.data(), 4, 4, 0, dst.data(), 8, 8, 0,
                                     (stbir_pixel_layout)9), 0);
}

TEST_CASE(CameraWarmup_SignatureAndStability)
{
    const auto dark = UniformSignature(32, 32, 20, 20, 20);
    const auto bright = UniformSignature(32, 32, 200, 200, 200);
    CHECK_NEAR(dark.luma, 20.0f, 0.5f);
    CHECK_NEAR(bright.luma, 200.0f, 0.5f);
    CHECK_TRUE(CameraWarmup::IsStable(dark, dark));
    CHECK_FALSE(CameraWarmup::IsStable(dark, bright));

    // 边界：恰好等于阈值视为稳定。
    const auto mixed = UniformSignature(32, 32, 21, 20, 20);
    CHECK_TRUE(CameraWarmup::IsStable(dark, mixed));
}

TEST_CASE(CameraWarmup_ConvergesOnlyAfterStableStreak)
{
    const auto a = UniformSignature(32, 32, 100, 100, 100);
    const auto b = UniformSignature(32, 32, 180, 180, 180);
    bool hasPrev = false;
    CameraWarmup::FrameSignature prev = {};
    int streak = 0;
    bool converged = false;

    // 帧 1、2 亮度变化剧烈，不应收敛。
    for (int frame = 1; frame <= 2; ++frame) {
        const auto cur = (frame == 1) ? a : b;
        if (CameraWarmup::ShouldConverge(hasPrev, prev, cur, frame, streak)) {
            converged = true;
            break;
        }
        streak = (hasPrev && CameraWarmup::IsStable(prev, cur)) ? streak + 1 : 0;
        prev = cur;
        hasPrev = true;
    }
    CHECK_FALSE(converged);

    // 帧 3 起稳定：帧 3 第 1 次稳定(未达 2 次)，帧 4 第 2 次稳定，帧 5 满足连续 2 次稳定。
    for (int frame = 3; frame <= 5 && !converged; ++frame) {
        const auto cur = UniformSignature(32, 32, 100, 100, 100);
        if (CameraWarmup::ShouldConverge(hasPrev, prev, cur, frame, streak)) {
            converged = true;
            break;
        }
        streak = (hasPrev && CameraWarmup::IsStable(prev, cur)) ? streak + 1 : 0;
        prev = cur;
        hasPrev = true;
    }
    CHECK_TRUE(converged);
}

TEST_CASE(CameraWarmup_OverexposedTransientNotConverged)
{
    // 遮挡移开后 AE 尚未回落：连续几帧“稳定地过曝”不能算收敛。
    const auto overexposed = UniformSignature(32, 32, 245, 245, 245);
    CHECK_TRUE(overexposed.luma >= CameraWarmup::kOverexposedLuma);
    CHECK_FALSE(CameraWarmup::ShouldConverge(
        true, overexposed, overexposed, 5, CameraWarmup::kStableStreakRequired));

    // 亮度回落到正常区间后才允许收敛。
    const auto normal = UniformSignature(32, 32, 110, 110, 110);
    CHECK_TRUE(CameraWarmup::ShouldConverge(
        true, normal, normal, 5, CameraWarmup::kStableStreakRequired));

    // 恰好等于阈值：仍视为过曝（与 Presence 层亮度上限 235 一致）。
    const auto boundary = UniformSignature(32, 32, 235, 235, 235);
    CHECK_FALSE(CameraWarmup::ShouldConverge(
        true, boundary, boundary, 5, CameraWarmup::kStableStreakRequired));
}

TEST_CASE(SamplePolicy_AdaptiveIntervals)
{
    // 在岗且近期有输入：使用基础周期（默认 5s）。
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_PRESENT, 0), 5);
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_PRESENT, 299999), 5);

    // 已确认离位：降频到 30s（用户配置更大时保留更大值）。
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_ABSENT, 20000), 30);
    CHECK_EQ(SamplePolicy_NextIntervalSec(60, PRESENCE_ABSENT, 20000), 30);
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_ABSENT, 0), 5);
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_UNKNOWN, 600000), 5);

    // 在位但连续 5 分钟无键鼠输入：降频到 15s。
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_PRESENT, 300000), 15);
    CHECK_EQ(SamplePolicy_NextIntervalSec(5, PRESENCE_PRESENT, 600000), 15);
    CHECK_EQ(SamplePolicy_NextIntervalSec(20, PRESENCE_PRESENT, 600000), 20);

    // 基础周期非法时回退默认值。
    CHECK_EQ(SamplePolicy_NextIntervalSec(0, PRESENCE_PRESENT, 0), 5);
    CHECK_EQ(SamplePolicy_NextIntervalSec(-3, PRESENCE_ABSENT, 20000), 30);
}
