#include "overlay_win32.h"

#include "logger/logger.h"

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

uint32_t PremultiplyPixel(BYTE r, BYTE g, BYTE b, BYTE a)
{
    const uint32_t pr = (static_cast<uint32_t>(r) * a + 127u) / 255u;
    const uint32_t pg = (static_cast<uint32_t>(g) * a + 127u) / 255u;
    const uint32_t pb = (static_cast<uint32_t>(b) * a + 127u) / 255u;
    return (static_cast<uint32_t>(a) << 24) | (pr << 16) | (pg << 8) | pb;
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

    memset(ov.pBits, 0, static_cast<size_t>(w) * static_cast<size_t>(h) * sizeof(uint32_t));
    uint32_t* pixels = static_cast<uint32_t*>(ov.pBits);

    const int maxBand = std::min(std::max(borderW, 1), std::min(w, h) / 2);
    const uint32_t solidPixel = PremultiplyPixel(r, g, b, 255);

    auto bandPixel = [&](int distance) -> uint32_t {
        if (solid) {
            return solidPixel;
        }
        if (maxBand <= 0) {
            return 0u;
        }
        int alpha = static_cast<int>(edgeAlpha) * (maxBand - distance) / maxBand;
        if (alpha < 0) {
            alpha = 0;
        } else if (alpha > 255) {
            alpha = 255;
        }
        return PremultiplyPixel(r, g, b, static_cast<BYTE>(alpha));
    };

    // 顶部边缘带（梯形裁剪，四角与左右带互不重复）
    for (int y = 0; y < maxBand; ++y) {
        const uint32_t pixel = bandPixel(y);
        const int xStart = y;
        const int xEnd = w - y;
        if (xEnd <= xStart) {
            continue;
        }
        uint32_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = xStart; x < xEnd; ++x) {
            row[x] = pixel;
        }
    }

    // 底部边缘带
    for (int d = 0; d < maxBand; ++d) {
        const int y = h - 1 - d;
        const uint32_t pixel = bandPixel(d);
        const int xStart = d;
        const int xEnd = w - d;
        if (xEnd <= xStart) {
            continue;
        }
        uint32_t* row = pixels + static_cast<size_t>(y) * static_cast<size_t>(w);
        for (int x = xStart; x < xEnd; ++x) {
            row[x] = pixel;
        }
    }

    // 左侧边缘带
    for (int x = 0; x < maxBand; ++x) {
        const uint32_t pixel = bandPixel(x);
        const int yStart = x;
        const int yEnd = h - x;
        if (yEnd <= yStart) {
            continue;
        }
        for (int y = yStart; y < yEnd; ++y) {
            pixels[static_cast<size_t>(y) * static_cast<size_t>(w) + x] = pixel;
        }
    }

    // 右侧边缘带
    for (int d = 0; d < maxBand; ++d) {
        const int x = w - 1 - d;
        const uint32_t pixel = bandPixel(d);
        const int yStart = d;
        const int yEnd = h - d;
        if (yEnd <= yStart) {
            continue;
        }
        for (int y = yStart; y < yEnd; ++y) {
            pixels[static_cast<size_t>(y) * static_cast<size_t>(w) + x] = pixel;
        }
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
    LOG_INFO(L"Overlay initialized: monitors=%d", static_cast<int>(g_overlays.size()));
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
    LOG_INFO(L"Overlay monitors rebuilt: count=%d", static_cast<int>(g_overlays.size()));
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
        const float extraRatio =
            std::clamp((fatigue_score - 100.0f) / 30.0f, 0.0f, 1.0f);
        borderW = min_w + static_cast<int>(static_cast<float>(max_w - min_w) * extraRatio);
        if (borderW < 1) {
            borderW = 1;
        }
        const int minAlpha = std::max(35, max_alpha / 4);
        const int alpha = minAlpha + static_cast<int>(
                                         static_cast<float>(max_alpha - minAlpha) *
                                         std::clamp(breath_phase, 0.0f, 1.0f));
        currentAlpha = static_cast<BYTE>(std::clamp(alpha, 0, 255));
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
