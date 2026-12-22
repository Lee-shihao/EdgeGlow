#include "overlay_win32.h"
#include <objbase.h>
#include <gdiplus.h>
#include <vector>
#include <algorithm>

using namespace Gdiplus;

struct MonitorOverlay {
    HWND hwnd = nullptr;
    RECT rect{};
};

static std::vector<MonitorOverlay> g_overlays;
static const wchar_t* OVERLAY_CLASS_NAME = L"EdgeGlowOverlayWndClass";
static bool g_classRegistered = false;
static bool g_currentlyVisible = false;

static LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT; // 双重保险：确保所有鼠标命中测试彻底穿透
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static BOOL CALLBACK MonitorEnumProc(HMONITOR hMonitor, HDC, LPRECT, LPARAM dwData) {
    HINSTANCE hInst = (HINSTANCE)dwData;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(hMonitor, &mi)) {
        int w = mi.rcMonitor.right - mi.rcMonitor.left;
        int h = mi.rcMonitor.bottom - mi.rcMonitor.top;

        DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        HWND hwnd = CreateWindowExW(
            exStyle, OVERLAY_CLASS_NAME, L"EdgeGlowOverlay",
            WS_POPUP,
            mi.rcMonitor.left, mi.rcMonitor.top, w, h,
            nullptr, nullptr, hInst, nullptr
        );
        if (hwnd) {
            g_overlays.push_back({ hwnd, mi.rcMonitor });
        }
    }
    return TRUE;
}

bool Overlay_Init(HINSTANCE hInstance) {
    if (!g_classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = OverlayWndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = OVERLAY_CLASS_NAME;
        if (!RegisterClassExW(&wc)) return false;
        g_classRegistered = true;
    }
    Overlay_RebuildMonitors(hInstance);
    return !g_overlays.empty();
}

void Overlay_RebuildMonitors(HINSTANCE hInstance) {
    Overlay_Shutdown();
    EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc, (LPARAM)hInstance);
    g_currentlyVisible = false;
}

void Overlay_Shutdown() {
    for (auto& ov : g_overlays) {
        if (ov.hwnd) {
            DestroyWindow(ov.hwnd);
        }
    }
    g_overlays.clear();
    g_currentlyVisible = false;
}

static void RenderSingleMonitorGlow(const MonitorOverlay& ov, int borderW, BYTE alpha, BYTE r, BYTE g, BYTE b) {
    int w = ov.rect.right - ov.rect.left;
    int h = ov.rect.bottom - ov.rect.top;
    if (w <= borderW * 2 || h <= borderW * 2) return;

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem = CreateCompatibleDC(hdcScreen);

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = w;
    bmi.bmiHeader.biHeight = -h; // Top-Down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* pBits = nullptr;
    HBITMAP hBmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &pBits, nullptr, 0);
    if (!hBmp || !pBits) {
        DeleteDC(hdcMem);
        ReleaseDC(nullptr, hdcScreen);
        return;
    }

    // 整张画布默认完全透明 (Alpha = 0)
    ZeroMemory(pBits, (size_t)w * h * 4);
    HBITMAP hOldBmp = (HBITMAP)SelectObject(hdcMem, hBmp);

    {
        Graphics gfx(hdcMem);
        gfx.SetSmoothingMode(SmoothingModeNone);
        gfx.SetPixelOffsetMode(PixelOffsetModeHalf);

        Color edgeCol(alpha, r, g, b);
        Color transCol(0, r, g, b);

        // 使用梯形裁剪路径防止屏幕四角光晕重叠加深
        // 1. 顶部边缘带
        {
            Point pts[4] = { {0, 0}, {w, 0}, {w - borderW, borderW}, {borderW, borderW} };
            GraphicsPath path;
            path.AddPolygon(pts, 4);
            gfx.SetClip(&path);
            LinearGradientBrush brush(Point(0, 0), Point(0, borderW), edgeCol, transCol);
            gfx.FillRectangle(&brush, 0, 0, w, borderW);
        }
        // 2. 底部边缘带
        {
            Point pts[4] = { {0, h}, {w, h}, {w - borderW, h - borderW}, {borderW, h - borderW} };
            GraphicsPath path;
            path.AddPolygon(pts, 4);
            gfx.SetClip(&path);
            LinearGradientBrush brush(Point(0, h), Point(0, h - borderW), edgeCol, transCol);
            gfx.FillRectangle(&brush, 0, h - borderW, w, borderW);
        }
        // 3. 左侧边缘带
        {
            Point pts[4] = { {0, 0}, {0, h}, {borderW, h - borderW}, {borderW, borderW} };
            GraphicsPath path;
            path.AddPolygon(pts, 4);
            gfx.SetClip(&path);
            LinearGradientBrush brush(Point(0, 0), Point(borderW, 0), edgeCol, transCol);
            gfx.FillRectangle(&brush, 0, 0, borderW, h);
        }
        // 4. 右侧边缘带
        {
            Point pts[4] = { {w, 0}, {w, h}, {w - borderW, h - borderW}, {w - borderW, borderW} };
            GraphicsPath path;
            path.AddPolygon(pts, 4);
            gfx.SetClip(&path);
            LinearGradientBrush brush(Point(w, 0), Point(w - borderW, 0), edgeCol, transCol);
            gfx.FillRectangle(&brush, w - borderW, 0, borderW, h);
        }
    }

    POINT ptSrc = { 0, 0 };
    POINT ptDst = { ov.rect.left, ov.rect.top };
    SIZE sizeWnd = { w, h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };

    UpdateLayeredWindow(ov.hwnd, hdcScreen, &ptDst, &sizeWnd, hdcMem, &ptSrc, 0, &bf, ULW_ALPHA);

    SelectObject(hdcMem, hOldBmp);
    DeleteObject(hBmp);
    DeleteDC(hdcMem);
    ReleaseDC(nullptr, hdcScreen);
}

void Overlay_Update(bool active, float fatigue_score, float breath_phase, COLORREF rgb_color, int min_w, int max_w, int max_alpha) {
    if (!active) {
        if (g_currentlyVisible) {
            for (auto& ov : g_overlays) {
                ShowWindow(ov.hwnd, SW_HIDE);
            }
            g_currentlyVisible = false;
        }
        return;
    }

    // 计算当前光晕宽度（随超时分数从 100 -> 130 线性变宽）
    float extraRatio = std::clamp((fatigue_score - 100.0f) / 30.0f, 0.0f, 1.0f);
    int borderW = min_w + (int)((max_w - min_w) * extraRatio);

    // 计算呼吸透明度
    int minAlpha = std::max(35, max_alpha / 4);
    BYTE currentAlpha = (BYTE)(minAlpha + (max_alpha - minAlpha) * std::clamp(breath_phase, 0.0f, 1.0f));

    BYTE r = GetRValue(rgb_color);
    BYTE g = GetGValue(rgb_color);
    BYTE b = GetBValue(rgb_color);

    for (auto& ov : g_overlays) {
        RenderSingleMonitorGlow(ov, borderW, currentAlpha, r, g, b);
        if (!g_currentlyVisible) {
            ShowWindow(ov.hwnd, SW_SHOWNOACTIVATE);
            SetWindowPos(ov.hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    g_currentlyVisible = true;
}
