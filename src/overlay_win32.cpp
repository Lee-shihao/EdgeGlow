#include "overlay_win32.h"

#include "logger/logger.h"
#include "overlay_math.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

const wchar_t* kOverlayClassName = L"EdgeGlowOverlayWndClass";
const int kSolidBorderWidth = 22;

struct MonitorOverlay {
    HWND hwnd = nullptr;
    RECT rect{};
    HDC hdcMem = nullptr;
    HBITMAP hBmp = nullptr;
    HBITMAP hOldBmp = nullptr;
    void* pBits = nullptr;
    int width = 0;
    int height = 0;
    int lastBorder = -1;
    DWORD lastColor = 0;
    bool lastSolid = false;
    bool rendered = false;
};

std::vector<MonitorOverlay> g_overlays;
bool g_classRegistered = false;
bool g_currentlyVisible = false;
bool g_lastRenderOk = true;
ULONGLONG g_lastFailureLogTick = 0;

void LogOverlayFailure(const wchar_t* what, DWORD error)
{
    const ULONGLONG now = GetTickCount64();
    if (now - g_lastFailureLogTick >= 1000) {
        g_lastFailureLogTick = now;
        Log_Win32Error(LOG_LEVEL_WARN, what, error);
    }
}

void ReleaseSurface(MonitorOverlay& ov)
{
    if (ov.hdcMem != nullptr) {
        if (ov.hOldBmp != nullptr) {
            (void)SelectObject(ov.hdcMem, ov.hOldBmp);
        }
        if (ov.hBmp != nullptr) {
            (void)DeleteObject(ov.hBmp);
        }
        (void)DeleteDC(ov.hdcMem);
    }
    ov.hdcMem = nullptr;
    ov.hBmp = nullptr;
    ov.hOldBmp = nullptr;
    ov.pBits = nullptr;
    ov.rendered = false;
    ov.width = 0;
    ov.height = 0;
}

bool EnsureSurface(MonitorOverlay& ov)
{
    const int width = ov.rect.right - ov.rect.left;
    const int height = ov.rect.bottom - ov.rect.top;
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (ov.hdcMem != nullptr && ov.pBits != nullptr &&
        ov.width == width && ov.height == height) {
        return true;
    }

    ReleaseSurface(ov);

    HDC hdcScreen = GetDC(nullptr);
    if (hdcScreen == nullptr) {
        LOG_WARN(L"Overlay GetDC(nullptr) failed");
        return false;
    }

    HDC hdcMem = CreateCompatibleDC(hdcScreen);
    if (hdcMem == nullptr) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay CreateCompatibleDC", GetLastError());
        ReleaseDC(nullptr, hdcScreen);
        return false;
    }

    BITMAPINFO bmi = {};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height; // Top-Down DIB
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    SetLastError(0);
    HBITMAP hBmp = CreateDIBSection(hdcMem, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    const DWORD dibError = (hBmp == nullptr) ? GetLastError() : 0;
    ReleaseDC(nullptr, hdcScreen);

    if (hBmp == nullptr || bits == nullptr) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay CreateDIBSection", dibError);
        if (hBmp != nullptr) {
            (void)DeleteObject(hBmp);
        }
        (void)DeleteDC(hdcMem);
        return false;
    }

    SetLastError(0);
    HBITMAP oldBmp = reinterpret_cast<HBITMAP>(SelectObject(hdcMem, hBmp));
    if (oldBmp == nullptr || oldBmp == reinterpret_cast<HBITMAP>(HGDI_ERROR)) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay SelectObject", GetLastError());
        (void)DeleteObject(hBmp);
        (void)DeleteDC(hdcMem);
        return false;
    }

    ov.hdcMem = hdcMem;
    ov.hBmp = hBmp;
    ov.hOldBmp = oldBmp;
    ov.pBits = bits;
    ov.width = width;
    ov.height = height;
    LOG_DEBUG(L"Overlay surface created: %dx%d", width, height);
    return true;
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT; // 双重保险：确保所有鼠标命中测试彻底穿透
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

BOOL CALLBACK MonitorEnumProc(HMONITOR hMonitor, HDC, LPRECT, LPARAM dwData)
{
    HINSTANCE hInst = reinterpret_cast<HINSTANCE>(dwData);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMonitor, &mi)) {
        Log_Win32Error(LOG_LEVEL_WARN, L"Overlay GetMonitorInfoW", GetLastError());
        return TRUE;
    }

    const int width = mi.rcMonitor.right - mi.rcMonitor.left;
    const int height = mi.rcMonitor.bottom - mi.rcMonitor.top;

    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                          WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    HWND hwnd = CreateWindowExW(
        exStyle, kOverlayClassName, L"EdgeGlowOverlay",
        WS_POPUP,
        mi.rcMonitor.left, mi.rcMonitor.top, width, height,
        nullptr, nullptr, hInst, nullptr);
    if (hwnd == nullptr) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay CreateWindowExW", GetLastError());
        return TRUE;
    }

    MonitorOverlay overlay;
    overlay.hwnd = hwnd;
    overlay.rect = mi.rcMonitor;
    if (!EnsureSurface(overlay)) {
        LOG_ERROR(L"Overlay failed to create surface for monitor %d,%d %dx%d",
                  mi.rcMonitor.left, mi.rcMonitor.top, width, height);
        (void)DestroyWindow(hwnd);
        return TRUE;
    }
    g_overlays.push_back(overlay);
    LOG_DEBUG(L"Overlay window created for monitor (%d,%d)-(%d,%d)",
              mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.bottom);
    return TRUE;
}

bool RenderMonitor(MonitorOverlay& ov, int borderW, BYTE edgeAlpha,
                   BYTE r, BYTE g, BYTE b, bool solid)
{
    if (!EnsureSurface(ov)) {
        return false;
    }
    const int w = ov.width;
    const int h = ov.height;
    if (w <= 0 || h <= 0) {
        return false;
    }
    const DWORD color = (static_cast<DWORD>(edgeAlpha) << 24) |
                        (static_cast<DWORD>(r) << 16) | (static_cast<DWORD>(g) << 8) | b;
    if (ov.rendered && ov.lastBorder == borderW && ov.lastColor == color && ov.lastSolid == solid)
        return true;

    if (!OverlayFillEdgeBands(static_cast<uint32_t*>(ov.pBits), w, h, borderW,
                              edgeAlpha, r, g, b, solid)) {
        return false;
    }

    HDC hdcScreen = GetDC(nullptr);
    if (hdcScreen == nullptr) {
        LOG_WARN(L"Overlay GetDC for UpdateLayeredWindow failed");
        return false;
    }

    POINT ptSrc = {0, 0};
    POINT ptDst = {ov.rect.left, ov.rect.top};
    SIZE sizeWnd = {w, h};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};

    SetLastError(0);
    const BOOL ok = UpdateLayeredWindow(ov.hwnd, hdcScreen, &ptDst, &sizeWnd,
                                        ov.hdcMem, &ptSrc, 0, &bf, ULW_ALPHA);
    const DWORD error = ok ? 0 : GetLastError();
    ReleaseDC(nullptr, hdcScreen);

    if (!ok) {
        LogOverlayFailure(L"Overlay UpdateLayeredWindow", error);
        return false;
    }
    ov.rendered = true;
    ov.lastBorder = borderW;
    ov.lastColor = color;
    ov.lastSolid = solid;
    return true;
}

} // namespace

bool Overlay_Init(HINSTANCE hInstance)
{
    if (!g_classRegistered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = OverlayWndProc;
        wc.hInstance = hInstance;
        wc.lpszClassName = kOverlayClassName;
        if (RegisterClassExW(&wc) == 0 &&
            GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay RegisterClassExW", GetLastError());
            return false;
        }
        g_classRegistered = true;
    }
    Overlay_RebuildMonitors(hInstance);
    LOG_DEBUG(L"Overlay initialized: monitors=%d", static_cast<int>(g_overlays.size()));
    return !g_overlays.empty();
}

void Overlay_RebuildMonitors(HINSTANCE hInstance)
{
    Overlay_Shutdown();
    if (!EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc,
                             reinterpret_cast<LPARAM>(hInstance))) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay EnumDisplayMonitors", GetLastError());
    }
    g_currentlyVisible = false;
    LOG_DEBUG(L"Overlay monitors rebuilt: count=%d", static_cast<int>(g_overlays.size()));
}

void Overlay_Shutdown()
{
    for (auto& ov : g_overlays) {
        ReleaseSurface(ov);
        if (ov.hwnd != nullptr) {
            (void)DestroyWindow(ov.hwnd);
        }
    }
    g_overlays.clear();
    g_currentlyVisible = false;
}

void Overlay_Update(bool active, float fatigue_score, float breath_phase, COLORREF rgb_color,
                    int min_w, int max_w, int max_alpha, OverlayRenderMode mode)
{
    if (!active) {
        if (g_currentlyVisible) {
            for (auto& ov : g_overlays) {
                if (ov.hwnd != nullptr) {
                    ShowWindow(ov.hwnd, SW_HIDE);
                }
            }
            g_currentlyVisible = false;
        }
        g_lastRenderOk = true;
        return;
    }

    int borderW = 1;
    BYTE currentAlpha = 255;
    BYTE r = 235;
    BYTE g = 45;
    BYTE b = 45;

    if (mode == OverlayRenderMode::SolidRed) {
        borderW = kSolidBorderWidth;
        currentAlpha = 255;
        r = 235;
        g = 45;
        b = 45;
    } else {
        const OverlayGlowParams params = OverlayComputeGlowParams(
            fatigue_score, breath_phase, min_w, max_w, max_alpha);
        borderW = params.border_width;
        currentAlpha = params.alpha;
        r = GetRValue(rgb_color);
        g = GetGValue(rgb_color);
        b = GetBValue(rgb_color);
    }

    bool allOk = true;
    for (auto& ov : g_overlays) {
        if (!RenderMonitor(ov, borderW, currentAlpha, r, g, b,
                           mode == OverlayRenderMode::SolidRed)) {
            allOk = false;
        }
        if (!g_currentlyVisible && ov.hwnd != nullptr) {
            ShowWindow(ov.hwnd, SW_SHOWNOACTIVATE);
            (void)SetWindowPos(ov.hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                               SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    g_currentlyVisible = true;
    g_lastRenderOk = allOk;
}

int Overlay_GetMonitorCount()
{
    return static_cast<int>(g_overlays.size());
}

bool Overlay_LastRenderSucceeded()
{
    return g_lastRenderOk;
}

bool Overlay_IsVisible()
{
    return g_currentlyVisible;
}
