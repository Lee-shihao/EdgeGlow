#pragma once

#include <stdint.h>

constexpr unsigned int EG_GLOW_PREVIEW_MS = 8000;

enum class OverlayEdge {
    Top = 0,
    Bottom,
    Left,
    Right
};

struct OverlayGlowParams {
    int border_width;
    uint8_t alpha;
};

// 8 秒短提示包络（测试预览 / 姿态短提示）：2 秒平滑淡入/淡出。
float OverlayShortReminderEnvelope(double elapsed_sec);

// 工作休息提醒包络：20 秒强脉冲波，静默冷却，逐波升级；周期 120 秒。
float OverlayWorkReminderEnvelope(double elapsed_sec);

float OverlayBreathPhase(double elapsed_sec);

// 正常呼吸光晕的边框宽度与透明度（纯函数，便于单元测试）。
OverlayGlowParams OverlayComputeGlowParams(float score, float breath_phase,
                                           int min_width, int max_width, int max_alpha);

// 生成预乘 Alpha 的 BGRA 像素值（0xAARRGGBB），供 UpdateLayeredWindow 使用。
uint32_t OverlayPremultiplyPixel(uint8_t r, uint8_t g, uint8_t b, uint8_t a);

// 将 width*height 的 BGRA 缓冲区先清零，再绘制四条边缘光带。返回 false 表示入参非法。
bool OverlayFillEdgeBands(uint32_t* pixels, int width, int height, int border_width,
                          uint8_t edge_alpha, uint8_t r, uint8_t g, uint8_t b, bool solid);

// 仅绘制一条边缘带（用于按工作区拆分的四个条带窗口）：
// Top/Bottom 沿 y 轴从外向内衰减，Left/Right 沿 x 轴；线性衰减，边界清晰。
bool OverlayFillEdgeStrip(uint32_t* pixels, int width, int height, OverlayEdge edge,
                          int border_width, uint8_t edge_alpha,
                          uint8_t r, uint8_t g, uint8_t b, bool solid);

// 提醒可见性决策：诊断测试优先；暂停/系统挂起/会议占用或全屏独占时抑制正常提醒。
bool OverlayShouldShowReminder(float score, bool test_glow, bool test_solid,
                               bool user_paused, bool system_suspended,
                               bool meeting_busy, bool fullscreen_blocked);
