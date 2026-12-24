#include "donation_window.h"

#include "logger/logger.h"
#include "localization.h"
#include "resource.h"

#include <objbase.h>
#include <gdiplus.h>
#include <windowsx.h>

#include <algorithm>
#include <cwchar>
#include <cmath>

using namespace Gdiplus;

namespace {

const wchar_t* kDonationClass = L"EdgeGlowDonationWindow";
const int kBaseW = 440;
const int kBaseH = 520;

HWND g_hwnd = nullptr;
HINSTANCE g_instance = nullptr;
float g_scale = 1.0f;
bool g_closeHovered = false;
FontFamily* g_family = nullptr;
Font* g_titleFont = nullptr;
Font* g_textFont = nullptr;
Font* g_smallFont = nullptr;
Bitmap* g_backbuffer = nullptr;
Bitmap* g_qrImage = nullptr;
int g_backW = 0;
int g_backH = 0;

const Color kColorBgTop(255, 21, 23, 28);
const Color kColorBgBottom(255, 14, 16, 20);
const Color kColorCard(255, 27, 30, 38);
const Color kColorCardBorder(255, 43, 47, 58);
const Color kColorTextPrimary(255, 243, 244, 246);
const Color kColorTextSecondary(255, 156, 163, 175);
const Color kColorAccent(255, 255, 94, 94);
const Color kColorGreen(255, 61, 214, 140);

int S(int value)
{
    return static_cast<int>(std::lround(static_cast<float>(value) * g_scale));
}

float SF(float value)
{
    return value * g_scale;
}

void AddRoundRect(GraphicsPath& path, const RectF& rect, float radius)
{
    const float diameter = std::min(radius * 2.0f, std::min(rect.Width, rect.Height));
    if (diameter <= 0.0f) {
        return;
    }
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y + rect.Height - diameter,
                diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.Y + rect.Height - diameter, diameter, diameter,
                90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Graphics& g, const RectF& rect, float radius, const Color& color)
{
    GraphicsPath path;
    AddRoundRect(path, rect, radius);
    SolidBrush brush(color);
    g.FillPath(&brush, &path);
}

void DrawRoundRect(Graphics& g, const RectF& rect, float radius,
                   const Color& color, float width)
{
    GraphicsPath path;
    AddRoundRect(path, rect, radius);
    Pen pen(color, width);
    g.DrawPath(&pen, &path);
}

void DrawText(Graphics& g, const wchar_t* text, const RectF& rect,
              const Font& font, const Color& color,
              StringAlignment hAlign = StringAlignmentNear)
{
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(hAlign);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(text != nullptr ? text : L"", -1, &font, rect, &format, &brush);
}

bool ResolveQrPath(wchar_t* path, size_t capacity)
{
    wchar_t exePath[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return false;
    }
    wchar_t* separator = wcsrchr(exePath, L'\\');
    if (separator == nullptr) {
        return false;
    }
    separator[1] = L'\0';
    const int written = swprintf(path, capacity, L"%lsassets\\wechat-donate.jpg", exePath);
    if (written <= 0) {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(path);
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool LoadQrImage()
{
    delete g_qrImage;
    g_qrImage = nullptr;

    wchar_t qrPath[MAX_PATH] = {};
    if (!ResolveQrPath(qrPath, MAX_PATH)) {
        LOG_WARN(L"Donation window: QR image not found");
        return false;
    }
    g_qrImage = new Bitmap(qrPath, FALSE);
    if (g_qrImage == nullptr || g_qrImage->GetLastStatus() != Ok) {
        delete g_qrImage;
        g_qrImage = nullptr;
        LOG_WARN(L"Donation window: failed to load QR image");
        return false;
    }
    return true;
}

bool CreateResources()
{
    static const wchar_t* const families[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"Segoe UI", L"Arial"
    };
    for (const wchar_t* familyName : families) {
        FontFamily* family = new FontFamily(familyName);
        if (family->GetLastStatus() == Ok) {
            g_family = family;
            break;
        }
        delete family;
    }
    if (g_family == nullptr) {
        return false;
    }
    g_titleFont = new Font(g_family, static_cast<REAL>(S(20)), FontStyleBold, UnitPixel);
    g_textFont = new Font(g_family, static_cast<REAL>(S(13)), FontStyleRegular, UnitPixel);
    g_smallFont = new Font(g_family, static_cast<REAL>(S(11)), FontStyleRegular, UnitPixel);
    return g_titleFont != nullptr && g_textFont != nullptr && g_smallFont != nullptr;
}

void DestroyResources()
{
    delete g_backbuffer; g_backbuffer = nullptr;
    delete g_qrImage; g_qrImage = nullptr;
    delete g_titleFont; g_titleFont = nullptr;
    delete g_textFont; g_textFont = nullptr;
    delete g_smallFont; g_smallFont = nullptr;
    delete g_family; g_family = nullptr;
    g_backW = g_backH = 0;
}

bool IsCloseHit(POINT pt)
{
    const float x = static_cast<float>(kBaseW - 48) * g_scale;
    const float y = SF(14.0f);
    const float size = SF(34.0f);
    return pt.x >= static_cast<LONG>(x) && pt.x < static_cast<LONG>(x + size) &&
           pt.y >= static_cast<LONG>(y) && pt.y < static_cast<LONG>(y + size);
}

void Render(Graphics& g, int width, int height)
{
    LinearGradientBrush background(Rect(0, 0, width, height),
                                   kColorBgTop, kColorBgBottom,
                                   LinearGradientModeVertical);
    g.FillRectangle(&background, 0, 0, width, height);

    const RectF titleRect(SF(24.0f), SF(16.0f), SF(340.0f), SF(36.0f));
    DrawText(g, EdgeGlow_Text(L"支持 EdgeGlow", L"Support EdgeGlow"),
             titleRect, *g_titleFont, kColorTextPrimary);

    const float closeX = static_cast<float>(width) - SF(48.0f);
    const RectF closeRect(closeX, SF(14.0f), SF(34.0f), SF(34.0f));
    FillRoundRect(g, closeRect, SF(17.0f),
                  g_closeHovered ? kColorAccent : kColorCard);
    DrawText(g, L"x", closeRect, *g_smallFont,
             g_closeHovered ? kColorTextPrimary : kColorTextSecondary,
             StringAlignmentCenter);

    const RectF card(SF(24.0f), SF(68.0f),
                     static_cast<float>(width) - SF(48.0f),
                     static_cast<float>(height) - SF(92.0f));
    FillRoundRect(g, card, SF(14.0f), kColorCard);
    DrawRoundRect(g, card, SF(14.0f), kColorCardBorder, 1.0f);

    const float qrSize = SF(300.0f);
    if (g_qrImage != nullptr) {
        const float imageW = static_cast<float>(g_qrImage->GetWidth());
        const float imageH = static_cast<float>(g_qrImage->GetHeight());
        const float scale = std::min(qrSize / imageW, qrSize / imageH);
        const float drawW = imageW * scale;
        const float drawH = imageH * scale;
        const float qrX = (static_cast<float>(width) - drawW) * 0.5f;
        const float qrY = SF(88.0f) + (qrSize - drawH) * 0.5f;
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(g_qrImage,
                    Rect(static_cast<INT>(qrX), static_cast<INT>(qrY),
                         static_cast<INT>(drawW), static_cast<INT>(drawH)));
    } else {
        const float qrX = (static_cast<float>(width) - qrSize) * 0.5f;
        const float qrY = SF(88.0f);
        const RectF missing(qrX, qrY, qrSize, qrSize);
        FillRoundRect(g, missing, SF(10.0f), kColorBgBottom);
        DrawText(g, EdgeGlow_Text(L"二维码加载失败", L"QR code could not be loaded"),
                 missing, *g_textFont,
                 kColorTextSecondary, StringAlignmentCenter);
    }

    const RectF hint(SF(48.0f), SF(400.0f),
                     static_cast<float>(width) - SF(96.0f), SF(52.0f));
    DrawText(g, EdgeGlow_Text(L"使用微信扫码，为 EdgeGlow 表达支持",
                              L"Scan with WeChat to support EdgeGlow"),
             hint, *g_textFont, kColorTextPrimary, StringAlignmentCenter);
    const RectF note(SF(48.0f), SF(446.0f),
                     static_cast<float>(width) - SF(96.0f), SF(28.0f));
    DrawText(g, EdgeGlow_Text(L"捐赠完全自愿，不影响任何功能",
                              L"Donations are optional and do not affect features"),
             note, *g_smallFont, kColorTextSecondary, StringAlignmentCenter);
}

LRESULT CALLBACK DonationWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        if (width > 0 && height > 0) {
            const int radius = S(16);
            HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                             radius * 2, radius * 2);
            if (region != nullptr) {
                (void)SetWindowRgn(hwnd, region, TRUE);
            }
            g_closeHovered = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_PAINT: {
        PAINTSTRUCT ps = {};
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc = {};
        GetClientRect(hwnd, &rc);
        const int width = rc.right - rc.left;
        const int height = rc.bottom - rc.top;
        if (width > 0 && height > 0) {
            if (g_backbuffer == nullptr || g_backW != width || g_backH != height) {
                delete g_backbuffer;
                g_backbuffer = new Bitmap(width, height, PixelFormat32bppPARGB);
                g_backW = width;
                g_backH = height;
            }
            if (g_backbuffer != nullptr && g_backbuffer->GetLastStatus() == Ok) {
                Graphics graphics(g_backbuffer);
                Render(graphics, width, height);
                Graphics screen(hdc);
                screen.DrawImage(g_backbuffer, 0, 0);
            }
        }
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_MOUSEMOVE: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const bool hovered = IsCloseHit(pt);
        if (hovered != g_closeHovered) {
            g_closeHovered = hovered;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (IsCloseHit(pt)) {
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    }

    case WM_NCHITTEST: {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        if (IsCloseHit(pt)) {
            return HTCLIENT;
        }
        if (pt.y >= 0 && pt.y < S(68)) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        if (g_hwnd == hwnd) {
            g_hwnd = nullptr;
        }
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

bool DonationWindow_Init(HINSTANCE hInstance)
{
    g_instance = hInstance;

    RECT workArea = {};
    (void)SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    if (workArea.right <= workArea.left || workArea.bottom <= workArea.top) {
        workArea = {0, 0, 1920, 1080};
    }

    HDC screen = GetDC(nullptr);
    int dpi = screen != nullptr ? GetDeviceCaps(screen, LOGPIXELSX) : 96;
    if (screen != nullptr) {
        ReleaseDC(nullptr, screen);
    }
    if (dpi <= 0) {
        dpi = 96;
    }
    const float dpiScale = static_cast<float>(dpi) / 96.0f;
    g_scale = dpiScale;
    if (g_scale < 0.6f) {
        g_scale = 0.6f;
    }
    if (!CreateResources()) {
        LOG_ERROR(L"Donation window: failed to create fonts");
        return false;
    }
    (void)LoadQrImage();

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = DonationWndProc;
    windowClass.hInstance = hInstance;
    windowClass.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kDonationClass;
    if (RegisterClassExW(&windowClass) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        LOG_ERROR(L"Donation window: RegisterClassExW failed");
        DestroyResources();
        return false;
    }

    const int width = S(kBaseW);
    const int height = S(kBaseH);
    const int x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;
    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kDonationClass,
                             EdgeGlow_Text(L"EdgeGlow 支持与捐赠",
                                           L"Support EdgeGlow"), WS_POPUP,
                             x, y, width, height,
                             nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        LOG_ERROR(L"Donation window: CreateWindowExW failed");
        DestroyResources();
        return false;
    }

    const int radius = S(16);
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                     radius * 2, radius * 2);
    if (region != nullptr) {
        (void)SetWindowRgn(g_hwnd, region, TRUE);
    }
    LOG_DEBUG(L"Donation window created");
    return true;
}

void DonationWindow_Show()
{
    if (g_hwnd == nullptr) {
        return;
    }
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void DonationWindow_Shutdown()
{
    if (g_hwnd != nullptr) {
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
    }
    DestroyResources();
    g_instance = nullptr;
}
