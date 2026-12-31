#pragma once
#include <windows.h>

enum class OverlayRenderMode {
    Normal = 0,
    SolidRed = 1
};

// 初始化多显示器覆盖窗口（必须在 GdiplusStartup 之后调用）
// max_band_dip：光晕最大宽度（96 DPI 逻辑像素），按每台显示器 DPI 换算为物理像素。
bool Overlay_Init(HINSTANCE hInstance, int max_band_dip);

// 重建显示器布局（响应 WM_DISPLAYCHANGE / 工作区变化时调用）
void Overlay_RebuildMonitors(HINSTANCE hInstance, int max_band_dip);

// 更新边缘提示状态（由主线程定时器/刷新消息驱动）
// active: 是否显示；fatigue_score: 当前工作负荷（用于动态加宽）；breath_phase: [0.0, 1.0] 呼吸相位（新包络直接传入 1.0）
// min_w / max_w 单位为 96 DPI 逻辑像素（DIP）；max_alpha 为峰值透明度。
void Overlay_Update(bool active, float fatigue_score, float breath_phase, COLORREF rgb_color,
                    int min_w, int max_w, int max_alpha,
                    OverlayRenderMode mode = OverlayRenderMode::Normal);

// 销毁所有覆盖窗口
void Overlay_Shutdown();

int Overlay_GetMonitorCount();
bool Overlay_LastRenderSucceeded();
bool Overlay_IsVisible();
