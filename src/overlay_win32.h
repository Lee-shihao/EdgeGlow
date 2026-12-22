#pragma once
#include <windows.h>

enum class OverlayRenderMode {
    Normal = 0,
    SolidRed = 1
};

// 初始化多显示器覆盖窗口（必须在 GdiplusStartup 之后调用）
bool Overlay_Init(HINSTANCE hInstance);

// 重建显示器布局（响应 WM_DISPLAYCHANGE 时调用）
void Overlay_RebuildMonitors(HINSTANCE hInstance);

// 更新边缘红光状态（由主线程定时器/刷新消息驱动）
// active: 是否显示红光；fatigue_score: 当前疲劳分（用于动态加宽光晕）；breath_phase: [0.0, 1.0] 呼吸相位
void Overlay_Update(bool active, float fatigue_score, float breath_phase, COLORREF rgb_color,
                    int min_w, int max_w, int max_alpha,
                    OverlayRenderMode mode = OverlayRenderMode::Normal);

// 销毁所有覆盖窗口
void Overlay_Shutdown();

int Overlay_GetMonitorCount();
bool Overlay_LastRenderSucceeded();
bool Overlay_IsVisible();
