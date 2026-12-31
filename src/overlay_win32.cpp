#include "overlay_win32.h"

#include "logger/logger.h"
#include "overlay_math.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

const wchar_t* kOverlayClassName = L"EdgeGlowOverlayWndClass";
const int kSolidBorderDip = 22;

struct OverlayStrip {
    HWND hwnd = nullptr;
    RECT rect{};
    OverlayEdge edge = OverlayEdge::Top;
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

struct MonitorOverlay {
    HMONITOR monitor = nullptr;
    RECT work{};
    UINT dpi = 96;
    int maxBandPx = 0;
    OverlayStrip strips[4];
    int stripCount = 0;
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

typedef HRESULT(WINAPI* GetDpiForMonitorFn)(HMONITOR, int, UINT*, UINT*);
constexpr int kMdtEffectiveDpi = 0;

UINT QueryMonitorDpi(HMONITOR monitor)
{
    static GetDpiForMonitorFn fn = nullptr;
    static bool resolved = false;
    if (!resolved) {
        resolved = true;
        HMODULE shcore = LoadLibraryW(L"Shcore.dll");
        if (shcore != nullptr) {
            fn = reinterpret_cast<GetDpiForMonitorFn>(
                reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")));
        }
    }
    if (fn != nullptr) {
        UINT dpiX = 96;
        UINT dpiY = 96;
        if (SUCCEEDED(fn(monitor, kMdtEffectiveDpi, &dpiX, &dpiY)) &&
            dpiX >= 48 && dpiX <= 480) {
            return dpiX;
        }
    }
    return 96;
}

// 将覆盖窗口置于 topmost 层中任务栏之下：既不压住任务栏，也低于后续弹出的系统通知/菜单。
void PlaceOverlayBelowTaskbar(HWND hwnd)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (tray != nullptr && tray != hwnd &&
        (GetWindowLongPtrW(tray, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0) {
        (void)SetWindowPos(hwnd, tray, 0, 0, 0, 0,
                           SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        return;
    }
    (void)SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                       SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

void ReleaseSurface(OverlayStrip& strip)
{
    if (strip.hdcMem != nullptr) {
        if (strip.hOldBmp != nullptr) {
            (void)SelectObject(strip.hdcMem, strip.hOldBmp);
        }
        if (strip.hBmp != nullptr) {
            (void)DeleteObject(strip.hBmp);
        }
        (void)DeleteDC(strip.hdcMem);
    }
    strip.hdcMem = nullptr;
    strip.hBmp = nullptr;
    strip.hOldBmp = nullptr;
    strip.pBits = nullptr;
    strip.rendered = false;
    strip.width = 0;
    strip.height = 0;
    strip.lastBorder = -1;
    strip.lastColor = 0;
    strip.lastSolid = false;
}

bool EnsureSurface(OverlayStrip& strip)
{
    const int width = strip.rect.right - strip.rect.left;
    const int height = strip.rect.bottom - strip.rect.top;
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (strip.hdcMem != nullptr && strip.pBits != nullptr &&
        strip.width == width && strip.height == height) {
        return true;
    }

    ReleaseSurface(strip);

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

    strip.hdcMem = hdcMem;
    strip.hBmp = hBmp;
    strip.hOldBmp = oldBmp;
    strip.pBits = bits;
    strip.width = width;
    strip.height = height;
    return true;
}

bool CreateStrip(HINSTANCE hInstance, const RECT& rect, OverlayEdge edge, OverlayStrip& strip)
{
    const int width = rect.right - rect.left;
    const int height = rect.bottom - rect.top;
    if (width <= 0 || height <= 0) {
        return false;
    }
    const DWORD exStyle = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                          WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    HWND hwnd = CreateWindowExW(
        exStyle, kOverlayClassName, L"EdgeGlowOverlay",
        WS_POPUP, rect.left, rect.top, width, height,
        nullptr, nullptr, hInstance, nullptr);
    if (hwnd == nullptr) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay CreateWindowExW", GetLastError());
        return false;
    }
    strip.hwnd = hwnd;
    strip.rect = rect;
    strip.edge = edge;
    if (!EnsureSurface(strip)) {
        LOG_ERROR(L"Overlay failed to create surface for strip %dx%d", width, height);
        (void)DestroyWindow(hwnd);
        strip.hwnd = nullptr;
        return false;
    }
    PlaceOverlayBelowTaskbar(hwnd);
    return true;
}

bool RenderStrip(OverlayStrip& strip, int borderPx, BYTE edgeAlpha,
                 BYTE r, BYTE g, BYTE b, bool solid)
{
    if (strip.hwnd == nullptr || !EnsureSurface(strip)) {
        return false;
    }
    const DWORD color = (static_cast<DWORD>(edgeAlpha) << 24) |
                        (static_cast<DWORD>(r) << 16) |
                        (static_cast<DWORD>(g) << 8) | b;
    if (strip.rendered && strip.lastBorder == borderPx &&
        strip.lastColor == color && strip.lastSolid == solid) {
        return true;
    }
    if (!OverlayFillEdgeStrip(static_cast<uint32_t*>(strip.pBits),
                              strip.width, strip.height, strip.edge,
                              borderPx, edgeAlpha, r, g, b, solid)) {
        return false;
    }

    HDC hdcScreen = GetDC(nullptr);
    if (hdcScreen == nullptr) {
        LOG_WARN(L"Overlay GetDC for UpdateLayeredWindow failed");
        return false;
    }
    POINT ptSrc = {0, 0};
    POINT ptDst = {strip.rect.left, strip.rect.top};
    SIZE sizeWnd = {strip.width, strip.height};
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    SetLastError(0);
    const BOOL ok = UpdateLayeredWindow(strip.hwnd, hdcScreen, &ptDst, &sizeWnd,
                                        strip.hdcMem, &ptSrc, 0, &bf, ULW_ALPHA);
    const DWORD error = ok ? 0 : GetLastError();
    ReleaseDC(nullptr, hdcScreen);
    if (!ok) {
        LogOverlayFailure(L"Overlay UpdateLayeredWindow", error);
        return false;
    }
    strip.rendered = true;
    strip.lastBorder = borderPx;
    strip.lastColor = color;
    strip.lastSolid = solid;
    return true;
}

LRESULT CALLBACK OverlayWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == WM_NCHITTEST) {
        return HTTRANSPARENT; // 双重保险：确保所有鼠标命中测试彻底穿透
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

struct MonitorEnumContext {
    HINSTANCE hInstance = nullptr;
    int maxBandDip = kSolidBorderDip;
};

BOOL CALLBACK MonitorEnumProc(HMONITOR hMonitor, HDC, LPRECT, LPARAM dwData)
{
    const MonitorEnumContext* context = reinterpret_cast<const MonitorEnumContext*>(dwData);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(hMonitor, &mi)) {
        Log_Win32Error(LOG_LEVEL_WARN, L"Overlay GetMonitorInfoW", GetLastError());
        return TRUE;
    }
    const RECT work = mi.rcWork;
    const int workW = work.right - work.left;
    const int workH = work.bottom - work.top;
    if (workW <= 0 || workH <= 0) {
        return TRUE;
    }

    const UINT dpi = QueryMonitorDpi(hMonitor);
    const int requestedDip = std::max(context->maxBandDip, kSolidBorderDip);
    int bandPx = MulDiv(requestedDip, static_cast<int>(dpi), 96);
    if (bandPx < 1) {
        bandPx = 1;
    }
    const int maxPossible = std::max(1, std::min(workW, workH) / 4);
    if (bandPx > maxPossible) {
        bandPx = maxPossible;
    }

    MonitorOverlay monitor{};
    monitor.monitor = hMonitor;
    monitor.work = work;
    monitor.dpi = dpi;
    monitor.maxBandPx = bandPx;

    auto addStrip = [&](OverlayEdge edge, const RECT& rect) {
        if (monitor.stripCount >= 4) {
            return;
        }
        OverlayStrip strip;
        if (CreateStrip(context->hInstance, rect, edge, strip)) {
            monitor.strips[monitor.stripCount++] = strip;
        }
    };

    // 只覆盖工作区（排除任务栏/停靠栏），上下条带贯通整个工作区宽度；
    // 左右条带避开上下条带高度，避免角落叠加双倍透明度。
    const RECT top = {work.left, work.top, work.right, work.top + bandPx};
    const RECT bottom = {work.left, work.bottom - bandPx, work.right, work.bottom};
    const RECT left = {work.left, work.top + bandPx, work.left + bandPx, work.bottom - bandPx};
    const RECT right = {work.right - bandPx, work.top + bandPx, work.right, work.bottom - bandPx};
    addStrip(OverlayEdge::Top, top);
    addStrip(OverlayEdge::Bottom, bottom);
    addStrip(OverlayEdge::Left, left);
    addStrip(OverlayEdge::Right, right);

    if (monitor.stripCount > 0) {
        g_overlays.push_back(monitor);
        LOG_DEBUG(L"Overlay strips created for monitor work area (%d,%d)-(%d,%d) dpi=%u band=%d",
                  work.left, work.top, work.right, work.bottom, dpi, bandPx);
    }
    return TRUE;
}

} // namespace

bool Overlay_Init(HINSTANCE hInstance, int max_band_dip)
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
    Overlay_RebuildMonitors(hInstance, max_band_dip);
    LOG_DEBUG(L"Overlay initialized: monitors=%d", static_cast<int>(g_overlays.size()));
    return !g_overlays.empty();
}

void Overlay_RebuildMonitors(HINSTANCE hInstance, int max_band_dip)
{
    Overlay_Shutdown();
    MonitorEnumContext context;
    context.hInstance = hInstance;
    context.maxBandDip = max_band_dip;
    if (!EnumDisplayMonitors(nullptr, nullptr, MonitorEnumProc,
                             reinterpret_cast<LPARAM>(&context))) {
        Log_Win32Error(LOG_LEVEL_ERROR, L"Overlay EnumDisplayMonitors", GetLastError());
    }
    g_currentlyVisible = false;
    LOG_DEBUG(L"Overlay monitors rebuilt: count=%d", static_cast<int>(g_overlays.size()));
}

void Overlay_Shutdown()
{
    for (auto& monitor : g_overlays) {
        for (int i = 0; i < monitor.stripCount; ++i) {
            ReleaseSurface(monitor.strips[i]);
            if (monitor.strips[i].hwnd != nullptr) {
                (void)DestroyWindow(monitor.strips[i].hwnd);
            }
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
            for (auto& monitor : g_overlays) {
                for (int i = 0; i < monitor.stripCount; ++i) {
                    if (monitor.strips[i].hwnd != nullptr) {
                        ShowWindow(monitor.strips[i].hwnd, SW_HIDE);
                    }
                }
            }
            g_currentlyVisible = false;
        }
        g_lastRenderOk = true;
        return;
    }

    int borderDip = 1;
    BYTE currentAlpha = 255;
    BYTE r = 235;
    BYTE g = 45;
    BYTE b = 45;
    const bool solid = (mode == OverlayRenderMode::SolidRed);
    if (solid) {
        borderDip = kSolidBorderDip;
        currentAlpha = 255;
        r = 235;
        g = 45;
        b = 45;
    } else {
        const int minDip = std::max(1, min_w);
        const int maxDip = std::max(minDip, max_w);
        const OverlayGlowParams params = OverlayComputeGlowParams(
            fatigue_score, breath_phase, minDip, maxDip, max_alpha);
        borderDip = params.border_width;
        currentAlpha = params.alpha;
        r = GetRValue(rgb_color);
        g = GetGValue(rgb_color);
        b = GetBValue(rgb_color);
    }

    bool allOk = true;
    for (auto& monitor : g_overlays) {
        int borderPx = MulDiv(borderDip, static_cast<int>(monitor.dpi), 96);
        borderPx = std::clamp(borderPx, 1, monitor.maxBandPx);
        for (int i = 0; i < monitor.stripCount; ++i) {
            if (!RenderStrip(monitor.strips[i], borderPx, currentAlpha, r, g, b, solid)) {
                allOk = false;
            }
        }
    }
    if (!g_currentlyVisible) {
        for (auto& monitor : g_overlays) {
            for (int i = 0; i < monitor.stripCount; ++i) {
                if (monitor.strips[i].hwnd != nullptr) {
                    ShowWindow(monitor.strips[i].hwnd, SW_SHOWNOACTIVATE);
                    PlaceOverlayBelowTaskbar(monitor.strips[i].hwnd);
                }
            }
        }
        g_currentlyVisible = true;
    }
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
