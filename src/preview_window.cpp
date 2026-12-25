#include "preview_window.h"

#include "config.h"
#include "fatigue_fsm.h"
#include "logger/logger.h"
#include "localization.h"
#include "resource.h"
#include "sample_policy.h"

#include <objbase.h>
#include <gdiplus.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

using namespace Gdiplus;

namespace {

const wchar_t* kPreviewClass = L"EdgeGlowPosePreviewWindow";
const UINT kPreviewTimerId = 4101;
const UINT kPreviewTimerMs = 100;
const int kPreviewSize = 192;
const int kBaseW = 440;
const int kBaseH = 672;

const Color kColorBgTop(255, 21, 23, 28);
const Color kColorBgBottom(255, 14, 16, 20);
const Color kColorCard(255, 27, 30, 38);
const Color kColorCardBorder(255, 43, 47, 58);
const Color kColorCardHover(255, 34, 38, 48);
const Color kColorCardHoverBorder(255, 100, 62, 62);
const Color kColorTextPrimary(255, 243, 244, 246);
const Color kColorTextSecondary(255, 156, 163, 175);
const Color kColorTextMuted(255, 107, 114, 128);
const Color kColorAccentA(255, 255, 94, 94);
const Color kColorAccentB(255, 235, 45, 45);
const Color kColorGreen(255, 61, 214, 140);
const Color kColorYellow(255, 251, 191, 36);
const Color kColorRed(255, 248, 113, 113);
const Color kColorPillGreen(255, 22, 58, 46);
const Color kColorPillYellow(255, 58, 48, 20);
const Color kColorPillRed(255, 58, 25, 28);
const Color kColorPillMuted(255, 37, 41, 50);

enum class StatusLevel { Ok, Warn, Error, Muted };

struct Edge {
    int a;
    int b;
};

// COCO-17 skeleton used by MoveNet.
const Edge kEdges[] = {
    {0, 1}, {0, 2}, {1, 3}, {2, 4},
    {0, 5}, {0, 6}, {5, 6},
    {5, 7}, {7, 9}, {6, 8}, {8, 10},
    {5, 11}, {6, 12}, {11, 12},
    {11, 13}, {13, 15}, {12, 14}, {14, 16}
};

struct PreviewLayout {
    RectF headerIcon;
    RectF headerTitle;
    RectF statusPill;
    RectF closeButton;
    RectF previewRect;
    RectF cards[4];
    RectF geometryLine;
    RectF hintLine;
    RectF pills[5];
};

HWND g_hwnd = nullptr;
HINSTANCE g_instance = nullptr;
SharedState* g_state = nullptr;
bool g_timerActive = false;
bool g_trackingLeave = false;
bool g_closeHovered = false;
float g_scale = 1.0f;
PreviewLayout g_layout;
FontFamily* g_family = nullptr;
Font* g_titleFont = nullptr;
Font* g_sectionFont = nullptr;
Font* g_cardLabelFont = nullptr;
Font* g_cardValueFont = nullptr;
Font* g_pillFont = nullptr;
Font* g_smallFont = nullptr;
HICON g_headerIconHandle = nullptr;
Bitmap* g_headerIcon = nullptr;
Bitmap* g_backbuffer = nullptr;
int g_backW = 0;
int g_backH = 0;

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
                  const Color& color, StringAlignment hAlign = StringAlignmentNear,
                  bool wrap = false)
{
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(hAlign);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetHotkeyPrefix(HotkeyPrefixNone);
    if (!wrap) {
        format.SetFormatFlags(StringFormatFlagsNoWrap);
    }
    g.DrawString(text != nullptr ? text : L"", -1, &font, rect, &format, &brush);
}

void DrawPill(Graphics& g, const RectF& rect, const wchar_t* text, StatusLevel level)
{
    Color background;
    Color foreground;
    switch (level) {
    case StatusLevel::Ok:
        background = kColorPillGreen;
        foreground = kColorGreen;
        break;
    case StatusLevel::Warn:
        background = kColorPillYellow;
        foreground = kColorYellow;
        break;
    case StatusLevel::Error:
        background = kColorPillRed;
        foreground = kColorRed;
        break;
    default:
        background = kColorPillMuted;
        foreground = kColorTextSecondary;
        break;
    }
    FillRoundRect(g, rect, rect.Height * 0.5f, background);
    DrawTextRect(g, text, rect, *g_pillFont, foreground, StringAlignmentCenter);
}

void DrawCard(Graphics& g, const RectF& rect, const wchar_t* label,
              const wchar_t* value, const Color& valueColor)
{
    FillRoundRect(g, rect, SF(12.0f), kColorCard);
    DrawRoundRect(g, rect, SF(12.0f), kColorCardBorder, 1.0f);
    const float pad = SF(14.0f);
    const RectF labelRect(rect.X + pad, rect.Y + SF(7.0f),
                          rect.Width - pad * 2.0f, SF(15.0f));
    const RectF valueRect(rect.X + pad, rect.Y + SF(24.0f),
                          rect.Width - pad * 2.0f, SF(22.0f));
    DrawTextRect(g, label, labelRect, *g_cardLabelFont, kColorTextSecondary);
    DrawTextRect(g, value, valueRect, *g_cardValueFont, valueColor);
}

void CopyFrameToBitmap(const uint8_t* frame, Bitmap& bitmap)
{
    BitmapData data{};
    const Rect lockRect(0, 0, kPreviewSize, kPreviewSize);
    if (bitmap.LockBits(&lockRect, ImageLockModeWrite, PixelFormat24bppRGB, &data) != Ok) {
        return;
    }
    for (int y = 0; y < kPreviewSize; ++y) {
        const uint8_t* src = frame + static_cast<size_t>(y) * kPreviewSize * 3;
        uint8_t* dst = static_cast<uint8_t*>(data.Scan0) +
                       static_cast<size_t>(y) * static_cast<size_t>(data.Stride);
        for (int x = 0; x < kPreviewSize; ++x) {
            dst[x * 3 + 0] = src[x * 3 + 2]; // RGB24 -> BGR24 in GDI+ 24bpp
            dst[x * 3 + 1] = src[x * 3 + 1];
            dst[x * 3 + 2] = src[x * 3 + 0];
        }
    }
    bitmap.UnlockBits(&data);
}

// ---------------- Layout ----------------

void BuildLayout(int width)
{
    g_layout = PreviewLayout{};
    const float margin = static_cast<float>(S(24));
    const float gap = static_cast<float>(S(10));
    const float contentW = static_cast<float>(width) - margin * 2.0f;

    const float headerTop = static_cast<float>(S(20));
    g_layout.headerIcon = RectF(margin, headerTop, static_cast<float>(S(32)),
                                static_cast<float>(S(32)));
    g_layout.headerTitle = RectF(margin + static_cast<float>(S(44)), headerTop,
                                 static_cast<float>(S(220)), static_cast<float>(S(36)));
    g_layout.closeButton = RectF(static_cast<float>(width) - margin - static_cast<float>(S(24)),
                                 headerTop + static_cast<float>(S(6)),
                                 static_cast<float>(S(24)), static_cast<float>(S(24)));
    g_layout.statusPill = RectF(g_layout.closeButton.X - static_cast<float>(S(10)) -
                                    static_cast<float>(S(76)),
                                headerTop + static_cast<float>(S(5)),
                                static_cast<float>(S(76)), static_cast<float>(S(26)));

    const float previewTop = static_cast<float>(S(70));
    const float previewSize = contentW;
    g_layout.previewRect = RectF(margin, previewTop, previewSize, previewSize);

    const float cardsTop = previewTop + previewSize + static_cast<float>(S(14));
    const float cardH = static_cast<float>(S(52));
    const float colW = (contentW - gap) / 2.0f;
    g_layout.cards[0] = RectF(margin, cardsTop, colW, cardH);
    g_layout.cards[1] = RectF(margin + colW + gap, cardsTop, colW, cardH);
    g_layout.cards[2] = RectF(margin, cardsTop + cardH + gap, colW, cardH);
    g_layout.cards[3] = RectF(margin + colW + gap, cardsTop + cardH + gap, colW, cardH);

    const float geometryTop = cardsTop + (cardH + gap) * 2.0f + static_cast<float>(S(4));
    g_layout.geometryLine = RectF(margin, geometryTop,
                                  contentW * 0.62f, static_cast<float>(S(18)));
    g_layout.hintLine = RectF(margin + contentW * 0.62f, geometryTop,
                              contentW * 0.38f, static_cast<float>(S(18)));

    const float pillTop = geometryTop + static_cast<float>(S(24));
    const float pillH = static_cast<float>(S(26));
    const float pillGap = static_cast<float>(S(8));
    const float pillW = (contentW - pillGap * 4.0f) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        g_layout.pills[i] = RectF(margin + static_cast<float>(i) * (pillW + pillGap),
                                  pillTop, pillW, pillH);
    }
}

// ---------------- Rendering ----------------

void DrawHeaderIcon(Graphics& g, const RectF& rect)
{
    if (g_headerIcon != nullptr && g_headerIcon->GetLastStatus() == Ok) {
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(g_headerIcon, rect);
        return;
    }
    FillRoundRect(g, rect, SF(7.0f), kColorAccentB);
    SolidBrush white(kColorTextPrimary);
    const float cx = rect.X + rect.Width * 0.5f;
    const float headCy = rect.Y + rect.Height * 0.36f;
    const float headR = rect.Width * 0.17f;
    g.FillEllipse(&white, cx - headR, headCy - headR, headR * 2.0f, headR * 2.0f);
    Pen pen(kColorTextPrimary, SF(2.4f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    const float shoulderW = rect.Width * 0.58f;
    g.DrawArc(&pen, cx - shoulderW * 0.5f, rect.Y + rect.Height * 0.45f,
              shoulderW, rect.Height * 0.45f, 200.0f, 140.0f);
}

void RenderPreviewContent(Graphics& g, const Telemetry& snapshot)
{
    const RectF& rect = g_layout.previewRect;
    FillRoundRect(g, rect, SF(12.0f), kColorCard);
    DrawRoundRect(g, rect, SF(12.0f), kColorCardBorder, 1.0f);

    if (!snapshot.preview_valid) {
        wchar_t subText[96] = {};
        const int interval = snapshot.sample_interval_sec > 0
                                 ? snapshot.sample_interval_sec
                                 : (Config_Get() != nullptr
                                        ? Config_Get()->sample_interval_sec
                                        : EG_SAMPLE_DEFAULT_INTERVAL_SEC);
        (void)swprintf(subText, 96,
                       EdgeGlow_Text(L"摄像头每 %d 秒采样一次，请保持正面光照",
                                     L"Camera captures every %d seconds; keep a front-facing light"),
                       interval);
        const float midY = rect.Y + rect.Height * 0.5f;
        DrawRoundRect(g, RectF(rect.X + SF(24.0f), midY - SF(46.0f),
                               rect.Width - SF(48.0f), SF(92.0f)),
                      SF(12.0f), kColorCardBorder, 1.0f);
        DrawTextRect(g, EdgeGlow_Text(L"等待首帧采样", L"Waiting for first frame"),
                     RectF(rect.X, midY - SF(24.0f),
                                               rect.Width, SF(28.0f)),
                     *g_sectionFont, kColorTextSecondary, StringAlignmentCenter);
        DrawTextRect(g, subText, RectF(rect.X, midY + SF(8.0f),
                                       rect.Width, SF(20.0f)),
                     *g_smallFont, kColorTextMuted, StringAlignmentCenter);
        return;
    }

    Bitmap frame(kPreviewSize, kPreviewSize, PixelFormat24bppRGB);
    CopyFrameToBitmap(snapshot.preview_frame, frame);

    GraphicsPath clipPath;
    AddRoundRect(clipPath, rect, SF(12.0f));
    const GraphicsState saved = g.Save();
    g.SetClip(&clipPath);
    g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
    g.DrawImage(&frame, rect);
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetSmoothingMode(SmoothingModeAntiAlias);

    for (const Edge& edge : kEdges) {
        const DebugKeypoint& a = snapshot.preview_keypoints[edge.a];
        const DebugKeypoint& b = snapshot.preview_keypoints[edge.b];
        const BYTE confidence = static_cast<BYTE>(
            50 + 205.0f * (a.score < b.score ? a.score : b.score));
        Pen skeleton(Color(confidence, 90, 230, 170), SF(2.0f));
        skeleton.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        g.DrawLine(&skeleton,
                   rect.X + a.x * rect.Width,
                   rect.Y + a.y * rect.Height,
                   rect.X + b.x * rect.Width,
                   rect.Y + b.y * rect.Height);
    }

    for (int i = 0; i < EG_INFERENCE_KEYPOINTS; ++i) {
        const DebugKeypoint& kp = snapshot.preview_keypoints[i];
        Color color;
        if (kp.score >= 0.5f) {
            color = Color(255, 75, 220, 130);
        } else if (kp.score >= 0.25f) {
            color = Color(255, 250, 190, 60);
        } else {
            color = Color(190, 200, 90, 90);
        }
        const float x = rect.X + kp.x * rect.Width;
        const float y = rect.Y + kp.y * rect.Height;
        SolidBrush halo(Color(200, 12, 14, 18));
        g.FillEllipse(&halo, x - SF(5.0f), y - SF(5.0f), SF(10.0f), SF(10.0f));
        SolidBrush brush(color);
        g.FillEllipse(&brush, x - SF(3.2f), y - SF(3.2f), SF(6.4f), SF(6.4f));
    }
    g.Restore(saved);

    // 重绘圆角描边，避免画面边缘覆盖边框。
    DrawRoundRect(g, rect, SF(12.0f), kColorCardBorder, 1.0f);
}

void Render(Graphics& g, int width, int height)
{
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetTextRenderingHint(TextRenderingHintClearTypeGridFit);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

    LinearGradientBrush background(PointF(0.0f, 0.0f),
                                   PointF(0.0f, static_cast<REAL>(height)),
                                   kColorBgTop, kColorBgBottom);
    g.FillRectangle(&background, 0, 0, width, height);

    Telemetry snapshot;
    RuntimeStatus runtime = RuntimeStatus::STARTING;
    float score = 0.0f;
    if (g_state != nullptr) {
        AcquireSRWLockShared(&g_state->telemetry_lock);
        snapshot = g_state->telemetry;
        ReleaseSRWLockShared(&g_state->telemetry_lock);
        runtime = static_cast<RuntimeStatus>(g_state->runtime_status.load());
        score = g_state->fatigue_score.load();
    }

    // Header
    DrawHeaderIcon(g, g_layout.headerIcon);
    DrawTextRect(g, EdgeGlow_Text(L"姿态预览", L"Pose preview"),
                 g_layout.headerTitle, *g_titleFont, kColorTextPrimary);

    StatusLevel headerLevel = StatusLevel::Ok;
    switch (runtime) {
    case RuntimeStatus::RUNNING:  headerLevel = StatusLevel::Ok; break;
    case RuntimeStatus::STARTING: headerLevel = StatusLevel::Warn; break;
    case RuntimeStatus::STOPPED:  headerLevel = StatusLevel::Muted; break;
    default:                      headerLevel = StatusLevel::Error; break;
    }
    DrawPill(g, g_layout.statusPill, RuntimeStatusText(runtime), headerLevel);

    // Close button
    if (g_closeHovered) {
        FillRoundRect(g, g_layout.closeButton, SF(6.0f), Color(255, 62, 28, 32));
    }
    {
        Pen closePen(g_closeHovered ? kColorRed : kColorTextSecondary, SF(1.6f));
        closePen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        const float pad = SF(8.0f);
        const RectF& c = g_layout.closeButton;
        g.DrawLine(&closePen, c.X + pad, c.Y + pad,
                   c.X + c.Width - pad, c.Y + c.Height - pad);
        g.DrawLine(&closePen, c.X + c.Width - pad, c.Y + pad,
                   c.X + pad, c.Y + c.Height - pad);
    }

    RenderPreviewContent(g, snapshot);

    wchar_t confidenceText[32] = L"—";
    wchar_t lumaText[32] = L"—";
    wchar_t inferenceText[32] = L"—";
    wchar_t geometryText[128] = {};
    (void)swprintf(geometryText, 128,
                   EdgeGlow_Text(L"肩宽 —  ·  颈距 —", L"Shoulder —  ·  Neck —"));
    if (snapshot.preview_valid) {
        (void)swprintf(confidenceText, 32, L"%.2f", snapshot.avg_confidence);
        (void)swprintf(lumaText, 32, L"%.1f", snapshot.avg_luma);
        (void)swprintf(inferenceText, 32, L"%.1f ms", snapshot.inference_ms);
        (void)swprintf(geometryText, 128,
                       EdgeGlow_Text(L"肩宽 %.3f  ·  颈距 %.3f",
                                     L"Shoulder %.3f  ·  Neck %.3f"),
                       snapshot.shoulder_width, snapshot.neck_dy);
    }

    const Color confidenceColor = snapshot.preview_valid
                                      ? (snapshot.avg_confidence >= 0.35f ? kColorGreen
                                         : (snapshot.avg_confidence >= 0.20f ? kColorYellow
                                                                            : kColorRed))
                                      : kColorTextMuted;
    const Color lumaColor = snapshot.preview_valid
                                ? (snapshot.avg_luma < 25.0f ? kColorRed
                                   : (snapshot.avg_luma < 60.0f ? kColorYellow
                                                                : kColorTextPrimary))
                                : kColorTextMuted;
    DrawCard(g, g_layout.cards[0], EdgeGlow_Text(L"平均置信度", L"Confidence"),
             confidenceText, confidenceColor);
    DrawCard(g, g_layout.cards[1], EdgeGlow_Text(L"画面亮度", L"Brightness"),
             lumaText, lumaColor);
    DrawCard(g, g_layout.cards[2], EdgeGlow_Text(L"推理耗时", L"Inference"),
             inferenceText, kColorTextPrimary);
    DrawCard(g, g_layout.cards[3], EdgeGlow_Text(L"运行模式", L"Mode"),
             IsMockBuild() ? L"MOCK" : L"REAL",
             IsMockBuild() ? kColorYellow : kColorTextPrimary);

    DrawTextRect(g, geometryText, g_layout.geometryLine, *g_smallFont, kColorTextSecondary);
    {
        wchar_t rhythmText[64] = {};
        (void)swprintf(rhythmText, 64,
                       EdgeGlow_Text(L"%d/%d 节律 · 工作负荷 %.0f",
                                     L"%d/%d rhythm · Load %.0f"),
                       Config_Get()->work_duration_min, Config_Get()->rest_duration_min, score);
        DrawTextRect(g, rhythmText, g_layout.hintLine, *g_smallFont, kColorTextMuted,
                     StringAlignmentFar);
    }

    struct FlagPill {
        const wchar_t* label;
        bool active;
        bool warningWhenActive;
    };
    const FlagPill flags[5] = {
        {EdgeGlow_Text(L"在位", L"Present"), snapshot.present, false},
        {EdgeGlow_Text(L"可用", L"Usable"), snapshot.pose_usable, false},
        {EdgeGlow_Text(L"前倾", L"Leaning"), snapshot.leaning, true},
        {EdgeGlow_Text(L"低头", L"Head down"), snapshot.head_down, true},
        {EdgeGlow_Text(L"静态", L"Static"), snapshot.static_posture, true}
    };
    for (int i = 0; i < 5; ++i) {
        StatusLevel level = StatusLevel::Muted;
        if (snapshot.preview_valid && flags[i].active) {
            level = flags[i].warningWhenActive ? StatusLevel::Warn : StatusLevel::Ok;
        }
        DrawPill(g, g_layout.pills[i], flags[i].label, level);
    }
}

// ---------------- Resources ----------------

Font* MakeFont(int pixelSize, int style)
{
    return new Font(g_family, static_cast<REAL>(S(pixelSize)), style, UnitPixel);
}

bool CreatePanelResources()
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

    if (g_instance != nullptr) {
        HICON raw = reinterpret_cast<HICON>(
            LoadImageW(g_instance, MAKEINTRESOURCEW(IDI_APP_ICON),
                       IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
        if (raw != nullptr) {
            g_headerIconHandle = raw;
            g_headerIcon = Bitmap::FromHICON(raw);
        }
    }

    g_titleFont = MakeFont(18, FontStyleBold);
    g_sectionFont = MakeFont(14, FontStyleBold);
    g_cardLabelFont = MakeFont(11, FontStyleRegular);
    g_cardValueFont = MakeFont(15, FontStyleBold);
    g_pillFont = MakeFont(11, FontStyleBold);
    g_smallFont = MakeFont(11, FontStyleRegular);
    return true;
}

void DestroyPanelResources()
{
    delete g_titleFont;       g_titleFont = nullptr;
    delete g_sectionFont;     g_sectionFont = nullptr;
    delete g_cardLabelFont;   g_cardLabelFont = nullptr;
    delete g_cardValueFont;   g_cardValueFont = nullptr;
    delete g_pillFont;        g_pillFont = nullptr;
    delete g_smallFont;       g_smallFont = nullptr;
    delete g_family;          g_family = nullptr;
    delete g_headerIcon;      g_headerIcon = nullptr;
    if (g_headerIconHandle != nullptr) {
        (void)DestroyIcon(g_headerIconHandle);
        g_headerIconHandle = nullptr;
    }
    delete g_backbuffer;      g_backbuffer = nullptr;
    g_backW = 0;
    g_backH = 0;
}

// ---------------- Interaction ----------------

bool IsCloseHit(POINT pt)
{
    const RECT closeRect = {
        static_cast<LONG>(std::lround(g_layout.closeButton.X)),
        static_cast<LONG>(std::lround(g_layout.closeButton.Y)),
        static_cast<LONG>(std::lround(g_layout.closeButton.X + g_layout.closeButton.Width)),
        static_cast<LONG>(std::lround(g_layout.closeButton.Y + g_layout.closeButton.Height))
    };
    return PtInRect(&closeRect, pt) != FALSE;
}

LRESULT CALLBACK PreviewWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        if (width > 0 && height > 0) {
            BuildLayout(width);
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
        PAINTSTRUCT ps;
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

    case WM_TIMER:
        if (wParam == kPreviewTimerId) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SHOWWINDOW:
        if (wParam != 0) {
            if (!g_timerActive) {
                (void)SetTimer(hwnd, kPreviewTimerId, kPreviewTimerMs, nullptr);
                g_timerActive = true;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (g_timerActive) {
            (void)KillTimer(hwnd, kPreviewTimerId);
            g_timerActive = false;
        }
        return 0;

    case WM_MOUSEMOVE: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (!g_trackingLeave) {
            TRACKMOUSEEVENT track = {};
            track.cbSize = sizeof(track);
            track.dwFlags = TME_LEAVE;
            track.hwndTrack = hwnd;
            (void)TrackMouseEvent(&track);
            g_trackingLeave = true;
        }
        const bool hit = IsCloseHit(pt);
        if (hit != g_closeHovered) {
            g_closeHovered = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_trackingLeave = false;
        if (g_closeHovered) {
            g_closeHovered = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && g_closeHovered) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;

    case WM_LBUTTONUP: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (IsCloseHit(pt)) {
            ShowWindow(hwnd, SW_HIDE);
        }
        return 0;
    }

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            ShowWindow(hwnd, SW_HIDE);
            return 0;
        }
        break;

    case WM_NCHITTEST: {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        if (IsCloseHit(pt)) {
            return HTCLIENT;
        }
        if (pt.y >= 0 && pt.y < S(68) && pt.x >= 0) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        if (g_timerActive) {
            (void)KillTimer(hwnd, kPreviewTimerId);
            g_timerActive = false;
        }
        DestroyPanelResources();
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

bool PreviewWindow_Init(HINSTANCE hInstance, SharedState* state)
{
    g_instance = hInstance;
    g_state = state;

    RECT workArea = {0, 0, 0, 0};
    (void)SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    if (workArea.right <= workArea.left || workArea.bottom <= workArea.top) {
        workArea.right = 1920;
        workArea.bottom = 1080;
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
    const float fitWidthScale =
        static_cast<float>(workArea.right - workArea.left - 40) / static_cast<float>(kBaseW);
    const float fitHeightScale =
        static_cast<float>(workArea.bottom - workArea.top - 40) / static_cast<float>(kBaseH);
    g_scale = std::min(dpiScale, std::min(fitWidthScale, fitHeightScale));
    if (g_scale < 0.6f) {
        g_scale = 0.6f;
    }

    if (!CreatePanelResources()) {
        LOG_ERROR(L"Preview window: failed to create fonts/font family");
        return false;
    }

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = PreviewWndProc;
    windowClass.hInstance = hInstance;
    windowClass.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kPreviewClass;
    if (RegisterClassExW(&windowClass) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        LOG_ERROR(L"Preview window: RegisterClassExW failed");
        DestroyPanelResources();
        return false;
    }

    const int width = S(kBaseW);
    const int height = S(kBaseH);
    const int x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;

    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kPreviewClass,
                             EdgeGlow_Text(L"EdgeGlow 姿态预览", L"EdgeGlow pose preview"),
                             WS_POPUP, x, y, width, height,
                             nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        LOG_ERROR(L"Preview window: CreateWindowExW failed");
        DestroyPanelResources();
        return false;
    }

    BuildLayout(width);
    const int radius = S(16);
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                     radius * 2, radius * 2);
    if (region != nullptr) {
        (void)SetWindowRgn(g_hwnd, region, TRUE);
    }
    LOG_DEBUG(L"Pose preview window created (scale=%.2f)", g_scale);
    return true;
}

void PreviewWindow_Show()
{
    if (g_hwnd == nullptr) {
        return;
    }
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void PreviewWindow_Shutdown()
{
    if (g_hwnd != nullptr) {
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
    }
    DestroyPanelResources();
    g_instance = nullptr;
    g_state = nullptr;
}
