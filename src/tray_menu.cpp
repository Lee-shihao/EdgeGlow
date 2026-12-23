#include "tray_menu.h"

#include "resource.h"

#include <objbase.h>
#include <gdiplus.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

using namespace Gdiplus;

namespace {

const wchar_t* kMenuClass = L"EdgeGlowTrayMenu";

const int kBaseWidth = 248;
const int kHeaderHeight = 60;
const int kItemHeight = 34;
const int kSepHeight = 9;
const int kRadius = 12;

const Color kColorBgTop(255, 23, 26, 32);
const Color kColorBgBottom(255, 15, 17, 22);
const Color kColorBorder(255, 48, 52, 64);
const Color kColorDivider(255, 38, 42, 52);
const Color kColorTextPrimary(255, 243, 244, 246);
const Color kColorTextNormal(255, 220, 223, 228);
const Color kColorTextSecondary(255, 156, 163, 175);
const Color kColorTextMuted(255, 107, 114, 128);
const Color kColorHoverFill(255, 34, 38, 48);
const Color kColorHoverBorder(255, 100, 62, 62);
const Color kColorPillGreen(255, 22, 58, 46);
const Color kColorPillYellow(255, 58, 48, 20);
const Color kColorPillRed(255, 58, 25, 28);
const Color kColorPillMuted(255, 37, 41, 50);
const Color kColorGreen(255, 61, 214, 140);
const Color kColorYellow(255, 251, 191, 36);
const Color kColorRed(255, 248, 113, 113);

HWND g_hwnd = nullptr;
const TrayMenuModel* g_model = nullptr;
bool g_active = false;
bool g_ready = false;
bool g_captured = false;
UINT g_result = 0;
int g_width = 0;
int g_height = 0;
float g_scale = 1.0f;
int g_hover = -1;
int g_pressed = -1;
std::vector<RECT> g_rows;

HICON g_iconHandle = nullptr;
Bitmap* g_iconBitmap = nullptr;

FontFamily* g_family = nullptr;
Font* g_titleFont = nullptr;
Font* g_subtitleFont = nullptr;
Font* g_badgeFont = nullptr;
Font* g_itemFont = nullptr;
Font* g_detailFont = nullptr;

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
    float diameter = radius * 2.0f;
    if (diameter > rect.Width) {
        diameter = rect.Width;
    }
    if (diameter > rect.Height) {
        diameter = rect.Height;
    }
    if (diameter <= 0.0f) {
        return;
    }
    path.AddArc(rect.X, rect.Y, diameter, diameter, 180.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y, diameter, diameter, 270.0f, 90.0f);
    path.AddArc(rect.X + rect.Width - diameter, rect.Y + rect.Height - diameter,
                diameter, diameter, 0.0f, 90.0f);
    path.AddArc(rect.X, rect.Y + rect.Height - diameter, diameter, diameter, 90.0f, 90.0f);
    path.CloseFigure();
}

void FillRoundRect(Graphics& g, const RectF& rect, float radius, const Color& color)
{
    SolidBrush brush(color);
    GraphicsPath path;
    AddRoundRect(path, rect, radius);
    g.FillPath(&brush, &path);
}

void DrawRoundRect(Graphics& g, const RectF& rect, float radius,
                   const Color& color, float width)
{
    Pen pen(color, width);
    GraphicsPath path;
    AddRoundRect(path, rect, radius);
    g.DrawPath(&pen, &path);
}

void DrawTextRect(Graphics& g, const wchar_t* text, const RectF& rect, const Font& font,
                  const Color& color, StringAlignment hAlign = StringAlignmentNear)
{
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(hAlign);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetHotkeyPrefix(HotkeyPrefixNone);
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    g.DrawString(text != nullptr ? text : L"", -1, &font, rect, &format, &brush);
}

float MeasureWidth(Graphics& g, const std::wstring& text, const Font& font)
{
    StringFormat format;
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetHotkeyPrefix(HotkeyPrefixNone);
    RectF bounds;
    g.MeasureString(text.c_str(), -1, &font, RectF(0.0f, 0.0f, 2000.0f, 100.0f),
                    &format, &bounds);
    return bounds.Width;
}

float MeasureTextWidth(const Font& font, const std::wstring& text)
{
    Bitmap probe(1, 1, PixelFormat32bppPARGB);
    Graphics g(&probe);
    return MeasureWidth(g, text, font);
}

void DrawCheck(Graphics& g, float cx, float cy, const Color& color)
{
    Pen pen(color, SF(1.8f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    g.DrawLine(&pen, cx - SF(5.0f), cy, cx - SF(1.5f), cy + SF(3.5f));
    g.DrawLine(&pen, cx - SF(1.5f), cy + SF(3.5f), cx + SF(5.0f), cy - SF(4.0f));
}

float GetScale()
{
    HDC dc = GetDC(nullptr);
    int dpi = dc != nullptr ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc != nullptr) {
        ReleaseDC(nullptr, dc);
    }
    if (dpi <= 0) {
        dpi = 96;
    }
    float scale = static_cast<float>(dpi) / 96.0f;
    if (scale < 0.8f) {
        scale = 0.8f;
    }
    if (scale > 3.0f) {
        scale = 3.0f;
    }
    return scale;
}

void EnsureIcon()
{
    if (g_iconBitmap != nullptr) {
        return;
    }
    HINSTANCE instance = GetModuleHandleW(nullptr);
    HICON raw = reinterpret_cast<HICON>(
        LoadImageW(instance, MAKEINTRESOURCEW(IDI_APP_ICON),
                   IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    if (raw == nullptr) {
        return;
    }
    g_iconHandle = raw;
    g_iconBitmap = Bitmap::FromHICON(raw);
    if (g_iconBitmap != nullptr && g_iconBitmap->GetLastStatus() != Ok) {
        delete g_iconBitmap;
        g_iconBitmap = nullptr;
    }
}

Font* MakeFont(int pixelSize, int style)
{
    return new Font(g_family, static_cast<REAL>(S(pixelSize)), style, UnitPixel);
}

bool CreateFonts()
{
    static const wchar_t* const kFamilies[] = {
        L"Microsoft YaHei UI", L"Microsoft YaHei", L"SimHei", L"Segoe UI", L"Arial"
    };
    g_family = nullptr;
    for (int i = 0; i < 5 && g_family == nullptr; ++i) {
        FontFamily* family = new FontFamily(kFamilies[i]);
        if (family->GetLastStatus() == Ok) {
            g_family = family;
        } else {
            delete family;
        }
    }
    if (g_family == nullptr) {
        return false;
    }
    g_titleFont = MakeFont(14, FontStyleBold);
    g_subtitleFont = MakeFont(11, FontStyleRegular);
    g_badgeFont = MakeFont(10, FontStyleBold);
    g_itemFont = MakeFont(13, FontStyleRegular);
    g_detailFont = MakeFont(11, FontStyleRegular);
    return true;
}

void DestroyFonts()
{
    delete g_titleFont;    g_titleFont = nullptr;
    delete g_subtitleFont; g_subtitleFont = nullptr;
    delete g_badgeFont;    g_badgeFont = nullptr;
    delete g_itemFont;     g_itemFont = nullptr;
    delete g_detailFont;   g_detailFont = nullptr;
    delete g_family;       g_family = nullptr;
}

void BuildLayout(int width, int& outHeight)
{
    int y = S(kHeaderHeight) + S(6);
    g_rows.assign(g_model != nullptr ? g_model->items.size() : 0u, RECT{});
    if (g_model != nullptr) {
        for (size_t i = 0; i < g_model->items.size(); ++i) {
            RECT r = {};
            if (g_model->items[i].kind == TrayMenuItem::Kind::Separator) {
                r.left = 0;
                r.top = y;
                r.right = width;
                r.bottom = y + S(kSepHeight);
                y += S(kSepHeight);
            } else {
                r.left = S(8);
                r.top = y;
                r.right = width - S(8);
                r.bottom = y + S(kItemHeight);
                y += S(kItemHeight);
            }
            g_rows[i] = r;
        }
    }
    outHeight = y + S(8);
}

void RenderMenu(Graphics& g)
{
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

    LinearGradientBrush background(PointF(0.0f, 0.0f),
                                   PointF(0.0f, static_cast<REAL>(g_height)),
                                   kColorBgTop, kColorBgBottom);
    g.FillRectangle(&background, 0, 0, g_width, g_height);

    {
        GraphicsPath borderPath;
        AddRoundRect(borderPath,
                     RectF(0.5f, 0.5f, static_cast<float>(g_width) - 1.0f,
                           static_cast<float>(g_height) - 1.0f),
                     SF(static_cast<float>(kRadius)));
        Pen borderPen(kColorBorder, 1.0f);
        g.DrawPath(&borderPen, &borderPath);
    }

    const float pad = SF(12.0f);
    const RectF iconRect(pad, SF(15.0f), SF(28.0f), SF(28.0f));
    if (g_iconBitmap != nullptr && g_iconBitmap->GetLastStatus() == Ok) {
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(g_iconBitmap, iconRect);
    } else {
        FillRoundRect(g, iconRect, SF(6.0f), kColorPillMuted);
    }

    const float textX = iconRect.X + iconRect.Width + SF(10.0f);
    const float badgeHeight = SF(20.0f);
    float badgeWidth = 0.0f;
    if (g_model != nullptr && !g_model->badge.empty()) {
        badgeWidth = MeasureWidth(g, g_model->badge, *g_badgeFont) + SF(16.0f);
    }
    const float rightPad = pad + (badgeWidth > 0.0f ? badgeWidth + SF(8.0f) : 0.0f);
    const RectF titleRect(textX, SF(9.0f),
                          static_cast<float>(g_width) - textX - rightPad,
                          SF(20.0f));
    if (g_model != nullptr) {
        DrawTextRect(g, g_model->title.c_str(), titleRect, *g_titleFont, kColorTextPrimary);
    }

    if (g_model != nullptr && badgeWidth > 0.0f) {
        const RectF badgeRect(static_cast<float>(g_width) - pad - badgeWidth,
                              SF(12.0f), badgeWidth, badgeHeight);
        Color background;
        Color foreground;
        switch (g_model->badgeLevel) {
        case TrayMenuBadgeLevel::Ok:
            background = kColorPillGreen;
            foreground = kColorGreen;
            break;
        case TrayMenuBadgeLevel::Warn:
            background = kColorPillYellow;
            foreground = kColorYellow;
            break;
        case TrayMenuBadgeLevel::Error:
            background = kColorPillRed;
            foreground = kColorRed;
            break;
        default:
            background = kColorPillMuted;
            foreground = kColorTextSecondary;
            break;
        }
        FillRoundRect(g, badgeRect, badgeHeight * 0.5f, background);
        DrawTextRect(g, g_model->badge.c_str(), badgeRect, *g_badgeFont, foreground,
                     StringAlignmentCenter);
    }

    if (g_model != nullptr) {
        const RectF subtitleRect(textX, SF(31.0f),
                                 static_cast<float>(g_width) - textX - pad,
                                 SF(16.0f));
        DrawTextRect(g, g_model->subtitle.c_str(), subtitleRect, *g_subtitleFont,
                     kColorTextSecondary);
    }

    Pen divider(kColorDivider, 1.0f);
    const float dividerY = SF(static_cast<float>(kHeaderHeight));
    g.DrawLine(&divider, pad, dividerY, static_cast<float>(g_width) - pad, dividerY);

    if (g_model == nullptr) {
        return;
    }
    for (size_t i = 0; i < g_model->items.size() && i < g_rows.size(); ++i) {
        const TrayMenuItem& item = g_model->items[i];
        const RECT& r = g_rows[i];
        const RectF row(static_cast<float>(r.left), static_cast<float>(r.top),
                        static_cast<float>(r.right - r.left),
                        static_cast<float>(r.bottom - r.top));
        if (item.kind == TrayMenuItem::Kind::Separator) {
            const float y = row.Y + row.Height * 0.5f;
            g.DrawLine(&divider, pad, y, static_cast<float>(g_width) - pad, y);
            continue;
        }

        const bool hover = item.enabled && g_hover == static_cast<int>(i);
        if (hover) {
            FillRoundRect(g, row, SF(8.0f), kColorHoverFill);
            DrawRoundRect(g, row, SF(8.0f), kColorHoverBorder, 1.0f);
        }

        const float innerPad = SF(12.0f);
        float reserve = 0.0f;
        if (!item.detail.empty()) {
            reserve = MeasureWidth(g, item.detail, *g_detailFont) + SF(8.0f);
        }
        if (item.checked) {
            reserve = std::max(reserve, SF(22.0f));
        }
        const RectF labelRect(row.X + innerPad, row.Y,
                              row.Width - innerPad * 2.0f - reserve, row.Height);
        const Color labelColor = !item.enabled
                                     ? kColorTextMuted
                                     : (hover ? kColorTextPrimary : kColorTextNormal);
        DrawTextRect(g, item.label.c_str(), labelRect, *g_itemFont, labelColor);

        if (!item.detail.empty()) {
            const RectF detailRect(row.X + row.Width - innerPad - reserve + SF(2.0f),
                                   row.Y, reserve - SF(2.0f), row.Height);
            DrawTextRect(g, item.detail.c_str(), detailRect, *g_detailFont,
                         item.enabled ? kColorTextSecondary : kColorTextMuted,
                         StringAlignmentFar);
        } else if (item.checked) {
            DrawCheck(g, row.X + row.Width - innerPad - SF(5.0f),
                      row.Y + row.Height * 0.5f, labelColor);
        }
    }
}

void PaintMenu(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC hdc = BeginPaint(hwnd, &ps);
    RECT rc = {};
    GetClientRect(hwnd, &rc);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    if (width > 0 && height > 0 && g_model != nullptr) {
        Bitmap backbuffer(width, height, PixelFormat32bppPARGB);
        if (backbuffer.GetLastStatus() == Ok) {
            Graphics graphics(&backbuffer);
            RenderMenu(graphics);
            Graphics screen(hdc);
            screen.DrawImage(&backbuffer, 0, 0);
        }
    }
    EndPaint(hwnd, &ps);
}

int HitTestItem(POINT pt)
{
    if (g_model == nullptr) {
        return -1;
    }
    for (size_t i = 0; i < g_rows.size() && i < g_model->items.size(); ++i) {
        const TrayMenuItem& item = g_model->items[i];
        if (item.kind != TrayMenuItem::Kind::Command || !item.enabled) {
            continue;
        }
        if (PtInRect(&g_rows[i], pt)) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

int MoveSelection(int current, int direction)
{
    if (g_model == nullptr || g_model->items.empty()) {
        return -1;
    }
    const int count = static_cast<int>(g_model->items.size());
    int cursor = current;
    for (int step = 0; step < count; ++step) {
        if (direction > 0) {
            cursor = cursor < 0 ? 0 : cursor + 1;
            if (cursor >= count) {
                cursor = 0;
            }
        } else {
            cursor = cursor < 0 ? count - 1 : (cursor - 1 + count) % count;
        }
        const TrayMenuItem& item = g_model->items[static_cast<size_t>(cursor)];
        if (item.kind == TrayMenuItem::Kind::Command && item.enabled) {
            return cursor;
        }
    }
    return -1;
}

void Finish(UINT command)
{
    g_result = command;
    g_active = false;
    if (g_hwnd != nullptr) {
        HWND hwnd = g_hwnd;
        g_hwnd = nullptr;
        if (g_captured) {
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            g_captured = false;
        }
        DestroyWindow(hwnd);
    }
}

LRESULT CALLBACK MenuWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        PaintMenu(hwnd);
        return 0;

    case WM_MOUSEMOVE: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        const int hit = HitTestItem(pt);
        if (hit != g_hover) {
            g_hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONDOWN: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT client = {};
        GetClientRect(hwnd, &client);
        if (!PtInRect(&client, pt)) {
            Finish(0);
            return 0;
        }
        g_pressed = HitTestItem(pt);
        if (g_pressed >= 0) {
            g_hover = g_pressed;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_LBUTTONUP: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT client = {};
        GetClientRect(hwnd, &client);
        const int hit = HitTestItem(pt);
        if (g_pressed >= 0 && hit == g_pressed && g_model != nullptr) {
            const UINT command = g_model->items[static_cast<size_t>(hit)].command;
            Finish(command);
            return 0;
        }
        g_pressed = -1;
        if (!PtInRect(&client, pt)) {
            Finish(0);
            return 0;
        }
        if (hit != g_hover) {
            g_hover = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
        Finish(0);
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            Finish(0);
            return 0;
        }
        if (wParam == VK_RETURN) {
            if (g_hover >= 0 && g_model != nullptr &&
                g_hover < static_cast<int>(g_model->items.size())) {
                const TrayMenuItem& item = g_model->items[static_cast<size_t>(g_hover)];
                if (item.kind == TrayMenuItem::Kind::Command && item.enabled) {
                    Finish(item.command);
                }
            }
            return 0;
        }
        if (wParam == VK_UP || wParam == VK_DOWN) {
            const int next = MoveSelection(g_hover, wParam == VK_DOWN ? 1 : -1);
            if (next != g_hover) {
                g_hover = next;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        return 0;

    case WM_ACTIVATE:
        if (LOWORD(wParam) == WA_INACTIVE && g_ready) {
            PostMessageW(hwnd, WM_CLOSE, 0, 0);
            return 0;
        }
        break;

    case WM_CANCELMODE:
        Finish(0);
        return 0;

    case WM_CLOSE:
        Finish(0);
        return 0;

    case WM_DESTROY:
        if (g_captured) {
            if (GetCapture() == hwnd) {
                ReleaseCapture();
            }
            g_captured = false;
        }
        if (g_hwnd == hwnd) {
            g_hwnd = nullptr;
        }
        g_active = false;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

bool EnsureClassRegistered()
{
    static bool registered = false;
    if (registered) {
        return true;
    }
    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = MenuWndProc;
    windowClass.hInstance = GetModuleHandleW(nullptr);
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kMenuClass;
    if (RegisterClassExW(&windowClass) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    registered = true;
    return true;
}

void ComputePopupPosition(POINT anchor, int width, int height, int& x, int& y)
{
    RECT work = {0, 0, 0, 0};
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    HMONITOR monitor = MonitorFromPoint(anchor, MONITOR_DEFAULTTONEAREST);
    if (monitor != nullptr && GetMonitorInfoW(monitor, &info)) {
        work = info.rcWork;
    } else {
        work.right = GetSystemMetrics(SM_CXSCREEN);
        work.bottom = GetSystemMetrics(SM_CYSCREEN);
    }
    const int margin = S(8);
    x = anchor.x;
    y = anchor.y - height;
    if (y < work.top + margin) {
        y = anchor.y;
    }
    if (x + width > work.right - margin) {
        x = work.right - margin - width;
    }
    if (x < work.left + margin) {
        x = work.left + margin;
    }
    if (y + height > work.bottom - margin) {
        y = work.bottom - margin - height;
    }
    if (y < work.top + margin) {
        y = work.top + margin;
    }
}

UINT ShowNativeFallback(HWND owner, const TrayMenuModel& model, POINT anchor)
{
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return 0;
    }
    std::wstring header = model.title;
    if (!model.subtitle.empty()) {
        header += L" | ";
        header += model.subtitle;
    }
    (void)AppendMenuW(menu, MF_STRING | MF_DISABLED | MF_GRAYED, 0, header.c_str());
    (void)AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (const TrayMenuItem& item : model.items) {
        if (item.kind == TrayMenuItem::Kind::Separator) {
            (void)AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            continue;
        }
        UINT flags = MF_STRING;
        if (!item.enabled) {
            flags |= MF_DISABLED | MF_GRAYED;
        }
        if (item.checked) {
            flags |= MF_CHECKED;
        }
        std::wstring text = item.label;
        if (!item.detail.empty()) {
            text += L"  ";
            text += item.detail;
        }
        (void)AppendMenuW(menu, flags, item.command, text.c_str());
    }
    (void)SetForegroundWindow(owner);
    const UINT command = static_cast<UINT>(
        TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_LEFTALIGN,
                         anchor.x, anchor.y, owner, nullptr));
    (void)PostMessageW(owner, WM_NULL, 0, 0);
    (void)DestroyMenu(menu);
    return command;
}

} // namespace

UINT TrayMenu_Popup(HWND owner, const TrayMenuModel& model, POINT anchor)
{
    if (model.items.empty()) {
        return 0;
    }
    if (!EnsureClassRegistered()) {
        return ShowNativeFallback(owner, model, anchor);
    }

    g_model = &model;
    g_scale = GetScale();
    if (!CreateFonts()) {
        DestroyFonts();
        g_model = nullptr;
        return ShowNativeFallback(owner, model, anchor);
    }
    EnsureIcon();

    // 标题与副标题按实际字宽扩展菜单宽度，保证左上角名称完整显示不被省略。
    const float pad = SF(12.0f);
    const float textX = pad + SF(28.0f) + SF(10.0f);
    float requiredWidth = static_cast<float>(S(kBaseWidth));
    if (!model.title.empty()) {
        const float titleWidth = MeasureTextWidth(*g_titleFont, model.title);
        float badgeWidth = 0.0f;
        if (!model.badge.empty()) {
            badgeWidth = MeasureTextWidth(*g_badgeFont, model.badge) + SF(16.0f);
        }
        const float headerNeed = textX + titleWidth + SF(10.0f) +
                                 (badgeWidth > 0.0f ? badgeWidth + SF(8.0f) : 0.0f) + pad;
        if (headerNeed > requiredWidth) {
            requiredWidth = headerNeed;
        }
    }
    if (!model.subtitle.empty()) {
        const float subtitleNeed =
            textX + MeasureTextWidth(*g_subtitleFont, model.subtitle) + pad;
        if (subtitleNeed > requiredWidth) {
            requiredWidth = subtitleNeed;
        }
    }
    g_width = static_cast<int>(std::ceil(requiredWidth));
    int computedHeight = 0;
    BuildLayout(g_width, computedHeight);
    g_height = computedHeight;

    int x = 0;
    int y = 0;
    ComputePopupPosition(anchor, g_width, g_height, x, y);

    g_active = true;
    g_ready = false;
    g_result = 0;
    g_hover = -1;
    g_pressed = -1;

    HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kMenuClass, L"",
                                WS_POPUP, x, y, g_width, g_height,
                                owner, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (hwnd == nullptr) {
        DestroyFonts();
        g_model = nullptr;
        return ShowNativeFallback(owner, model, anchor);
    }
    g_hwnd = hwnd;

    const int radius = S(kRadius);
    HRGN region = CreateRoundRectRgn(0, 0, g_width + 1, g_height + 1,
                                     radius * 2, radius * 2);
    if (region != nullptr) {
        (void)SetWindowRgn(hwnd, region, FALSE);
    }

    ShowWindow(hwnd, SW_SHOW);
    (void)SetForegroundWindow(hwnd);
    (void)SetFocus(hwnd);
    (void)SetCapture(hwnd);
    g_captured = true;
    g_ready = true;
    InvalidateRect(hwnd, nullptr, FALSE);
    UpdateWindow(hwnd);

    MSG message = {};
    while (g_active && g_hwnd != nullptr) {
        const BOOL result = GetMessageW(&message, nullptr, 0, 0);
        if (result <= 0) {
            if (result == 0) {
                PostQuitMessage(static_cast<int>(message.wParam));
            }
            break;
        }
        (void)TranslateMessage(&message);
        (void)DispatchMessageW(&message);
    }

    if (g_hwnd != nullptr) {
        HWND leftover = g_hwnd;
        g_hwnd = nullptr;
        if (g_captured) {
            if (GetCapture() == leftover) {
                ReleaseCapture();
            }
            g_captured = false;
        }
        DestroyWindow(leftover);
    }
    DestroyFonts();
    g_model = nullptr;
    g_active = false;
    return g_result;
}

void TrayMenu_Shutdown()
{
    DestroyFonts();
    delete g_iconBitmap;
    g_iconBitmap = nullptr;
    if (g_iconHandle != nullptr) {
        (void)DestroyIcon(g_iconHandle);
        g_iconHandle = nullptr;
    }
}
