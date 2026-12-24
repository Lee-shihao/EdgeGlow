#include "status_window.h"

#include "camera_mf.h"
#include "config.h"
#include "fatigue_fsm.h"
#include "logger/logger.h"
#include "localization.h"
#include "resource.h"
#include "version.h"
#include "tray_win32.h"

#include <objbase.h>
#include <gdiplus.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <vector>

using namespace Gdiplus;

namespace {

const wchar_t* kStatusClass = L"EdgeGlowStatusWindow";
const UINT kPanelTimerId = 3001;
const UINT kPanelTimerMs = 250;
const int kBaseW = 640;
const int kBaseH = 940;
const UINT kPauseToggleCommand = 0xFFFFu;

const int kHitQuickBase = 0;
const int kHitChipBase = 4;
const int kHitClose = 10;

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
const Color kColorProgressTrack(255, 40, 44, 54);

enum class StatusLevel { Ok, Warn, Error, Muted };

enum class HitKind { Command, Close };

struct HitTarget {
    HitKind kind;
    RECT rect;
    UINT command;
};

struct PanelFonts {
    Font* title = nullptr;
    Font* score = nullptr;
    Font* section = nullptr;
    Font* cardLabel = nullptr;
    Font* cardValue = nullptr;
    Font* button = nullptr;
    Font* small = nullptr;
    Font* pill = nullptr;
    Font* log = nullptr;
    Font* chip = nullptr;
};

const int kChipCount = 6;

struct PanelLayout {
    RectF headerIcon;
    RectF headerTitle;
    RectF headerVersion;
    RectF statusPill;
    RectF closeButton;
    RectF scoreText;
    RectF scoreLabel;
    RectF progressBar;
    RectF cards[4];
    RectF quickTitle;
    RectF quickButtons[4];
    RectF diagTitle;
    RectF diagRows[4];
    RectF chips[kChipCount];
    RectF statsTitle;
    RectF statsLine1;
    RectF statsLine2;
    RectF logTitle;
    RectF logArea;
};

const UINT kQuickCommands[4] = {
    EG_CMD_CALIBRATE, EG_CMD_TEST_GLOW, EG_CMD_RESET, kPauseToggleCommand
};

const UINT kChipCommands[kChipCount] = {
    EG_CMD_EXPORT_DIAG, EG_CMD_OPEN_LOG_DIR, EG_CMD_SHOW_PREVIEW,
    EG_CMD_CYCLE_LOG_LEVEL, EG_CMD_DONATE, EG_CMD_GITHUB_STAR
};

HWND g_hwnd = nullptr;
HINSTANCE g_instance = nullptr;
SharedState* g_state = nullptr;
HWND g_commandTarget = nullptr;
bool g_timerActive = false;
bool g_trackingLeave = false;
float g_scale = 1.0f;
PanelLayout g_layout;
std::vector<HitTarget> g_hits;
int g_hoverIndex = -1;
FontFamily* g_family = nullptr;
PanelFonts g_fonts;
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

RECT ToRect(const RectF& r)
{
    RECT rect;
    rect.left = static_cast<LONG>(std::lround(r.X));
    rect.top = static_cast<LONG>(std::lround(r.Y));
    rect.right = static_cast<LONG>(std::lround(r.X + r.Width));
    rect.bottom = static_cast<LONG>(std::lround(r.Y + r.Height));
    return rect;
}

// ---------------- GDI+ helpers ----------------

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

void FillRoundRect(Graphics& g, const RectF& rect, float radius, Brush* brush)
{
    GraphicsPath path;
    AddRoundRect(path, rect, radius);
    g.FillPath(brush, &path);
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
                  StringAlignment vAlign = StringAlignmentCenter, bool wrap = false)
{
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(hAlign);
    format.SetLineAlignment(vAlign);
    format.SetTrimming(StringTrimmingEllipsisCharacter);
    format.SetHotkeyPrefix(HotkeyPrefixNone);
    if (!wrap) {
        format.SetFormatFlags(StringFormatFlagsNoWrap);
    }
    g.DrawString(text != nullptr ? text : L"", -1, &font, rect, &format, &brush);
}

float MeasureTextWidth(const wchar_t* text, const Font& font)
{
    if (text == nullptr || text[0] == L'\0') {
        return 0.0f;
    }
    Bitmap probe(1, 1, PixelFormat32bppPARGB);
    Graphics g(&probe);
    StringFormat format;
    format.SetFormatFlags(StringFormatFlagsNoWrap);
    format.SetHotkeyPrefix(HotkeyPrefixNone);
    RectF bounds;
    g.MeasureString(text, -1, &font, RectF(0.0f, 0.0f, 4000.0f, 200.0f),
                    &format, &bounds);
    return bounds.Width;
}

// ---------------- Icons ----------------

void DrawIconTarget(Graphics& g, float cx, float cy, const Color& color)
{
    Pen pen(color, SF(1.6f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    const float r = SF(6.5f);
    const float inner = SF(2.2f);
    g.DrawEllipse(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f);
    g.DrawEllipse(&pen, cx - inner, cy - inner, inner * 2.0f, inner * 2.0f);
    g.DrawLine(&pen, cx - r - SF(3), cy, cx - r + SF(2), cy);
    g.DrawLine(&pen, cx + r - SF(2), cy, cx + r + SF(3), cy);
    g.DrawLine(&pen, cx, cy - r - SF(3), cx, cy - r + SF(2));
    g.DrawLine(&pen, cx, cy + r - SF(2), cx, cy + r + SF(3));
}

void DrawIconBulb(Graphics& g, float cx, float cy, const Color& color)
{
    Pen pen(color, SF(1.6f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    const float r = SF(5.5f);
    g.DrawEllipse(&pen, cx - r, cy - r - SF(2), r * 2.0f, r * 2.0f);
    g.DrawLine(&pen, cx - SF(3), cy + r - SF(1), cx - SF(2.5f), cy + r + SF(3));
    g.DrawLine(&pen, cx + SF(3), cy + r - SF(1), cx + SF(2.5f), cy + r + SF(3));
    g.DrawLine(&pen, cx - SF(2.5f), cy + r + SF(3), cx + SF(2.5f), cy + r + SF(3));
    g.DrawLine(&pen, cx - r - SF(4), cy - r - SF(4), cx - r - SF(1), cy - r - SF(1));
    g.DrawLine(&pen, cx + r + SF(4), cy - r - SF(4), cx + r + SF(1), cy - r - SF(1));
}

void DrawIconRefresh(Graphics& g, float cx, float cy, const Color& color)
{
    Pen pen(color, SF(1.6f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    const float r = SF(6.5f);
    g.DrawArc(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f, -70.0f, 300.0f);
    const float angle = -70.0f * 3.14159265f / 180.0f;
    const float ax = cx + r * std::cos(angle);
    const float ay = cy + r * std::sin(angle);
    PointF arrow[3] = {
        PointF(ax + SF(4.5f), ay + SF(0.5f)),
        PointF(ax - SF(1.5f), ay - SF(4.5f)),
        PointF(ax - SF(1.5f), ay + SF(3.0f))
    };
    SolidBrush brush(color);
    g.FillPolygon(&brush, arrow, 3);
}

void DrawIconPause(Graphics& g, float cx, float cy, const Color& color, bool showPlay)
{
    Pen pen(color, SF(1.6f));
    const float r = SF(8.0f);
    g.DrawEllipse(&pen, cx - r, cy - r, r * 2.0f, r * 2.0f);
    SolidBrush brush(color);
    if (showPlay) {
        PointF arrow[3] = {
            PointF(cx - SF(3), cy - SF(4.5f)),
            PointF(cx - SF(3), cy + SF(4.5f)),
            PointF(cx + SF(5), cy)
        };
        g.FillPolygon(&brush, arrow, 3);
    } else {
        g.FillRectangle(&brush, cx - SF(4), cy - SF(4.5f), SF(2.6f), SF(9.0f));
        g.FillRectangle(&brush, cx + SF(1.4f), cy - SF(4.5f), SF(2.6f), SF(9.0f));
    }
}

void DrawHeaderIcon(Graphics& g, const RectF& rect)
{
    // 与托盘/窗口标题图标共用 IDI_APP_ICON，保证品牌视觉单一数据源。
    if (g_headerIcon != nullptr && g_headerIcon->GetLastStatus() == Ok) {
        g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
        g.DrawImage(g_headerIcon, rect);
        return;
    }

    // 资源加载失败时的最小回退：深色底座 + 红色描边 + 白色剪影。
    LinearGradientBrush gradient(PointF(rect.X, rect.Y),
                                 PointF(rect.X + rect.Width, rect.Y + rect.Height),
                                 Color(255, 34, 37, 44), Color(255, 17, 19, 23));
    FillRoundRect(g, rect, SF(7.0f), &gradient);
    Pen border(kColorAccentA, SF(1.6f));
    g.DrawRectangle(&border, rect.X + SF(1.0f), rect.Y + SF(1.0f),
                    rect.Width - SF(2.0f), rect.Height - SF(2.0f));

    const Color white(255, 243, 244, 246);
    SolidBrush whiteBrush(white);
    const float cx = rect.X + rect.Width * 0.5f;
    const float headCy = rect.Y + rect.Height * 0.39f;
    const float headR = rect.Width * 0.14f;
    g.FillEllipse(&whiteBrush, cx - headR, headCy - headR, headR * 2.0f, headR * 2.0f);
    Pen pen(white, SF(2.4f));
    pen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
    const float shoulderW = rect.Width * 0.52f;
    g.DrawArc(&pen, cx - shoulderW * 0.5f, rect.Y + rect.Height * 0.47f,
              shoulderW, rect.Height * 0.48f, 200.0f, 140.0f);
}

// ---------------- Data helpers ----------------

const wchar_t* StateValueText(AppState state)
{
    switch (state) {
    case AppState::NORMAL_WORK:        return EdgeGlow_Text(L"在位工作", L"At desk");
    case AppState::SLOUCHING:          return EdgeGlow_Text(L"不良姿态", L"Poor posture");
    case AppState::AWAY_RESTING:       return EdgeGlow_Text(L"离开恢复", L"Away / resting");
    case AppState::PAUSED_MANUAL:      return EdgeGlow_Text(L"手动暂停", L"Manually paused");
    case AppState::PAUSED_MEETING:     return EdgeGlow_Text(L"会议占用", L"Meeting / camera occupied");
    case AppState::PAUSED_SYSTEM:      return EdgeGlow_Text(L"系统挂起", L"System suspended");
    case AppState::UNKNOWN:            return EdgeGlow_Text(L"暂无法判断", L"Awaiting observation");
    case AppState::LOW_ACTIVITY:       return EdgeGlow_Text(L"久未活动", L"Low activity");
    default:                           return EdgeGlow_Text(L"未知", L"Unknown");
    }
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
    DrawTextRect(g, text, rect, *g_fonts.pill, foreground,
                 StringAlignmentCenter, StringAlignmentCenter);
}

void DrawCard(Graphics& g, const RectF& rect, const wchar_t* label,
              const wchar_t* value, const Color& valueColor)
{
    FillRoundRect(g, rect, SF(12.0f), kColorCard);
    DrawRoundRect(g, rect, SF(12.0f), kColorCardBorder, 1.0f);
    const float pad = SF(16.0f);
    const RectF labelRect(rect.X + pad, rect.Y + SF(9.0f), rect.Width - pad * 2.0f, SF(16.0f));
    const RectF valueRect(rect.X + pad, rect.Y + SF(27.0f), rect.Width - pad * 2.0f, SF(28.0f));
    DrawTextRect(g, label, labelRect, *g_fonts.cardLabel, kColorTextSecondary);
    DrawTextRect(g, value, valueRect, *g_fonts.cardValue, valueColor);
}

void DrawProgressBar(Graphics& g, const RectF& rect, float ratio)
{
    FillRoundRect(g, rect, rect.Height * 0.5f, kColorProgressTrack);
    if (ratio <= 0.0f) {
        return;
    }
    if (ratio > 1.0f) {
        ratio = 1.0f;
    }
    float fillWidth = rect.Width * ratio;
    if (fillWidth < rect.Height) {
        fillWidth = rect.Height;
    }
    const RectF fill(rect.X, rect.Y, fillWidth, rect.Height);
    LinearGradientBrush gradient(PointF(rect.X, rect.Y),
                                 PointF(rect.X + rect.Width, rect.Y),
                                 kColorAccentA, kColorAccentB);
    FillRoundRect(g, fill, rect.Height * 0.5f, &gradient);
}

// ---------------- Layout ----------------

void BuildLayout(int width, int height)
{
    (void)height;
    g_layout = PanelLayout{};

    const float margin = static_cast<float>(S(24));
    const float gap = static_cast<float>(S(12));
    const float contentW = static_cast<float>(width) - margin * 2.0f;
    const float colW = (contentW - gap) / 2.0f;

    const float headerTop = static_cast<float>(S(20));
    const float headerH = static_cast<float>(S(36));
    g_layout.headerIcon = RectF(margin, headerTop, static_cast<float>(S(32)),
                                static_cast<float>(S(32)));
    // 标题按实际字宽布局，避免 "EdgeGlow" 在高 DPI/字体回退时被省略号截断。
    float titleWidth = static_cast<float>(S(100));
    if (g_fonts.title != nullptr) {
        const float measured = MeasureTextWidth(L"EdgeGlow", *g_fonts.title);
        if (measured + SF(8.0f) > titleWidth) {
            titleWidth = measured + SF(8.0f);
        }
    }
    g_layout.headerTitle = RectF(margin + static_cast<float>(S(44)), headerTop,
                                 titleWidth, headerH);
    g_layout.headerVersion = RectF(g_layout.headerTitle.X + titleWidth + SF(8.0f),
                                   headerTop, static_cast<float>(S(100)), headerH);
    g_layout.closeButton = RectF(static_cast<float>(width) - margin - static_cast<float>(S(24)),
                                 headerTop + static_cast<float>(S(6)),
                                 static_cast<float>(S(24)), static_cast<float>(S(24)));
    g_layout.statusPill = RectF(g_layout.closeButton.X - static_cast<float>(S(10)) -
                                    static_cast<float>(S(76)),
                                headerTop + static_cast<float>(S(5)),
                                static_cast<float>(S(76)), static_cast<float>(S(26)));

    g_layout.scoreText = RectF(margin, static_cast<float>(S(64)),
                               static_cast<float>(S(320)), static_cast<float>(S(46)));
    g_layout.scoreLabel = RectF(margin, static_cast<float>(S(112)),
                                static_cast<float>(S(220)), static_cast<float>(S(18)));
    g_layout.progressBar = RectF(margin, static_cast<float>(S(136)),
                                 contentW, static_cast<float>(S(8)));

    const float cardsTop = static_cast<float>(S(160));
    const float cardH = static_cast<float>(S(62));
    g_layout.cards[0] = RectF(margin, cardsTop, colW, cardH);
    g_layout.cards[1] = RectF(margin + colW + gap, cardsTop, colW, cardH);
    g_layout.cards[2] = RectF(margin, cardsTop + cardH + gap, colW, cardH);
    g_layout.cards[3] = RectF(margin + colW + gap, cardsTop + cardH + gap, colW, cardH);

    g_layout.quickTitle = RectF(margin, static_cast<float>(S(314)),
                                static_cast<float>(S(220)), static_cast<float>(S(20)));
    const float buttonsTop = static_cast<float>(S(340));
    const float buttonH = static_cast<float>(S(62));
    g_layout.quickButtons[0] = RectF(margin, buttonsTop, colW, buttonH);
    g_layout.quickButtons[1] = RectF(margin + colW + gap, buttonsTop, colW, buttonH);
    g_layout.quickButtons[2] = RectF(margin, buttonsTop + buttonH + gap, colW, buttonH);
    g_layout.quickButtons[3] = RectF(margin + colW + gap, buttonsTop + buttonH + gap, colW, buttonH);

    g_layout.diagTitle = RectF(margin, static_cast<float>(S(494)),
                               static_cast<float>(S(220)), static_cast<float>(S(20)));
    const float rowTop = static_cast<float>(S(520));
    const float rowH = static_cast<float>(S(34));
    for (int i = 0; i < 4; ++i) {
        g_layout.diagRows[i] = RectF(margin, rowTop + static_cast<float>(i) * rowH, contentW, rowH);
    }

    const float chipTop = static_cast<float>(S(666));
    const float chipH = static_cast<float>(S(26));
    const float chipGap = static_cast<float>(S(8));
    const float chipW = (contentW - chipGap * static_cast<float>(kChipCount - 1)) /
                        static_cast<float>(kChipCount);
    for (int i = 0; i < kChipCount; ++i) {
        g_layout.chips[i] = RectF(margin + static_cast<float>(i) * (chipW + chipGap),
                                  chipTop, chipW, chipH);
    }

    g_layout.statsTitle = RectF(margin, static_cast<float>(S(710)),
                                static_cast<float>(S(220)), static_cast<float>(S(20)));
    g_layout.statsLine1 = RectF(margin, static_cast<float>(S(734)),
                                contentW, static_cast<float>(S(20)));
    g_layout.statsLine2 = RectF(margin, static_cast<float>(S(756)),
                                contentW, static_cast<float>(S(20)));
    g_layout.logTitle = RectF(margin, static_cast<float>(S(794)),
                              static_cast<float>(S(220)), static_cast<float>(S(20)));
    g_layout.logArea = RectF(margin, static_cast<float>(S(820)),
                             contentW, static_cast<float>(S(96)));

    g_hits.clear();
    for (int i = 0; i < 4; ++i) {
        g_hits.push_back(HitTarget{HitKind::Command, ToRect(g_layout.quickButtons[i]),
                                   kQuickCommands[i]});
    }
    for (int i = 0; i < kChipCount; ++i) {
        g_hits.push_back(HitTarget{HitKind::Command, ToRect(g_layout.chips[i]),
                                   kChipCommands[i]});
    }
    g_hits.push_back(HitTarget{HitKind::Close, ToRect(g_layout.closeButton), 0});
}

// ---------------- Rendering ----------------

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
    AppState appState = AppState::NORMAL_WORK;
    RuntimeStatus runtime = RuntimeStatus::STARTING;
    float score = 0.0f;
    bool paused = false;
    long long remainingSeconds = -1;
    int calibStatus = 0;

    if (g_state != nullptr) {
        AcquireSRWLockShared(&g_state->telemetry_lock);
        snapshot = g_state->telemetry;
        ReleaseSRWLockShared(&g_state->telemetry_lock);
        appState = g_state->current_state.load();
        runtime = static_cast<RuntimeStatus>(g_state->runtime_status.load());
        score = g_state->fatigue_score.load();
        calibStatus = g_state->calib_status.load();
        paused = Tray_IsUserPaused();
        if (!paused && snapshot.last_sample_tick_ms > 0) {
            const unsigned long long nowTick = GetTickCount64();
            const unsigned long long elapsedMs =
                nowTick >= snapshot.last_sample_tick_ms
                    ? nowTick - snapshot.last_sample_tick_ms
                    : 0ULL;
            const long long elapsedSec = static_cast<long long>(elapsedMs / 1000ULL);
            const int interval = snapshot.sample_interval_sec > 0
                                     ? snapshot.sample_interval_sec
                                     : Config_Get()->sample_interval_sec;
            remainingSeconds = interval > elapsedSec
                                   ? static_cast<long long>(interval) - elapsedSec
                                   : 0;
        }
    }

    // Header
    DrawHeaderIcon(g, g_layout.headerIcon);
    DrawTextRect(g, L"EdgeGlow", g_layout.headerTitle, *g_fonts.title, kColorTextPrimary);
    wchar_t versionText[32];
    swprintf(versionText, 32, L"v%ls", EDGEGLOW_VERSION_TEXT);
    DrawTextRect(g, versionText, g_layout.headerVersion,
                 *g_fonts.small, kColorTextMuted);

    StatusLevel headerLevel = StatusLevel::Ok;
    switch (runtime) {
    case RuntimeStatus::RUNNING:  headerLevel = StatusLevel::Ok; break;
    case RuntimeStatus::STARTING: headerLevel = StatusLevel::Warn; break;
    case RuntimeStatus::STOPPED:  headerLevel = StatusLevel::Muted; break;
    default:                      headerLevel = StatusLevel::Error; break;
    }
    DrawPill(g, g_layout.statusPill, RuntimeStatusText(runtime), headerLevel);

    // Close button
    const bool closeHovered = (g_hoverIndex == kHitClose);
    if (closeHovered) {
        FillRoundRect(g, g_layout.closeButton, SF(6.0f), Color(255, 62, 28, 32));
    }
    {
        Pen closePen(closeHovered ? kColorRed : kColorTextSecondary, SF(1.6f));
        closePen.SetLineCap(LineCapRound, LineCapRound, DashCapRound);
        const float pad = SF(8.0f);
        const RectF& c = g_layout.closeButton;
        g.DrawLine(&closePen, c.X + pad, c.Y + pad,
                   c.X + c.Width - pad, c.Y + c.Height - pad);
        g.DrawLine(&closePen, c.X + c.Width - pad, c.Y + pad,
                   c.X + pad, c.Y + c.Height - pad);
    }

    // Work load
    wchar_t scoreBuffer[32];
    swprintf(scoreBuffer, 32, L"%.0f", score);
    DrawTextRect(g, scoreBuffer, g_layout.scoreText, *g_fonts.score,
                 score >= 100.0f ? Color(255, 255, 107, 107) : kColorTextPrimary);
    DrawTextRect(g, EdgeGlow_Text(L"当前工作负荷", L"Work load"),
                 g_layout.scoreLabel, *g_fonts.cardLabel, kColorTextSecondary);
    {
        wchar_t rhythmLabel[64] = {};
        (void)swprintf(rhythmLabel, 64,
                       EdgeGlow_Text(L"内置节律：%d 分钟工作 · %d 分钟休息",
                                     L"Rhythm: %d min work · %d min rest"),
                       EG_WORK_DURATION_SEC / 60, EG_REST_DURATION_SEC / 60);
        const float margin = static_cast<float>(S(24));
        const RectF rhythmRect(static_cast<float>(width) - margin - static_cast<float>(S(260)),
                               g_layout.scoreLabel.Y, static_cast<float>(S(260)),
                               g_layout.scoreLabel.Height);
        DrawTextRect(g, rhythmLabel, rhythmRect, *g_fonts.log, kColorTextMuted,
                     StringAlignmentFar);
    }
    DrawProgressBar(g, g_layout.progressBar, score / 100.0f);

    // Summary cards
    wchar_t nextBuffer[32];
    if (paused) {
        wcscpy(nextBuffer, EdgeGlow_Text(L"已暂停", L"Paused"));
    } else if (snapshot.last_sample_tick_ms == 0) {
        wcscpy(nextBuffer, EdgeGlow_Text(L"等待中", L"Waiting"));
    } else if (remainingSeconds <= 0) {
        wcscpy(nextBuffer, EdgeGlow_Text(L"即将采样", L"Sampling soon"));
    } else {
        swprintf(nextBuffer, 32, EdgeGlow_Text(L"%lld 秒", L"%lld sec"), remainingSeconds);
    }

    const wchar_t* cameraValue = EdgeGlow_Text(L"尚未采集", L"No sample");
    switch (snapshot.camera_status) {
    case static_cast<int>(CaptureStatus::SUCCESS):         cameraValue = EdgeGlow_Text(L"已连接", L"Connected"); break;
    case static_cast<int>(CaptureStatus::DEVICE_BUSY):     cameraValue = EdgeGlow_Text(L"被占用", L"Busy"); break;
    case static_cast<int>(CaptureStatus::NO_CAMERA_FOUND): cameraValue = EdgeGlow_Text(L"未检测到", L"Not found"); break;
    case static_cast<int>(CaptureStatus::CAPTURE_FAILED):  cameraValue = EdgeGlow_Text(L"采集失败", L"Capture failed"); break;
    default: break;
    }

    const wchar_t* aiValue = EdgeGlow_Text(L"正常", L"Normal");
    if (IsMockBuild()) {
        aiValue = EdgeGlow_Text(L"MOCK 模拟", L"MOCK");
    } else if (runtime == RuntimeStatus::MODEL_ERROR) {
        aiValue = EdgeGlow_Text(L"模型异常", L"Model error");
    } else if (runtime == RuntimeStatus::INFERENCE_ERROR) {
        aiValue = EdgeGlow_Text(L"推理异常", L"Inference error");
    } else if (snapshot.last_sample_tick_ms == 0) {
        aiValue = EdgeGlow_Text(L"等待中", L"Waiting");
    }

    DrawCard(g, g_layout.cards[0], EdgeGlow_Text(L"当前姿态", L"Posture"), StateValueText(appState), kColorTextPrimary);
    DrawCard(g, g_layout.cards[1], EdgeGlow_Text(L"下次采样", L"Next sample"), nextBuffer, kColorTextPrimary);
    DrawCard(g, g_layout.cards[2], EdgeGlow_Text(L"摄像头", L"Camera"), cameraValue,
             runtime == RuntimeStatus::CAMERA_ERROR ? kColorRed : kColorTextPrimary);
    DrawCard(g, g_layout.cards[3], EdgeGlow_Text(L"AI 推理", L"AI inference"), aiValue,
             IsMockBuild() ? kColorYellow
                           : (runtime == RuntimeStatus::MODEL_ERROR ||
                                      runtime == RuntimeStatus::INFERENCE_ERROR
                                  ? kColorRed
                                  : kColorTextPrimary));

    // Quick actions
    DrawTextRect(g, EdgeGlow_Text(L"快速操作", L"Quick actions"),
                 g_layout.quickTitle, *g_fonts.section, kColorTextPrimary);
    static const wchar_t* const kQuickLabels[4] = {
        EdgeGlow_Text(L"姿态校准", L"Calibrate"),
        EdgeGlow_Text(L"测试红光", L"Test glow"),
        EdgeGlow_Text(L"重置负荷", L"Reset load"),
        EdgeGlow_Text(L"暂停提醒", L"Pause")
    };
    for (int i = 0; i < 4; ++i) {
        const bool hovered = (g_hoverIndex == kHitQuickBase + i);
        FillRoundRect(g, g_layout.quickButtons[i], SF(12.0f),
                      hovered ? kColorCardHover : kColorCard);
        DrawRoundRect(g, g_layout.quickButtons[i], SF(12.0f),
                      hovered ? kColorCardHoverBorder : kColorCardBorder, 1.0f);
        const RectF& button = g_layout.quickButtons[i];
        const float cx = button.X + button.Width * 0.5f;
        const float iconCy = button.Y + SF(21.0f);
        const Color iconColor = hovered ? kColorTextPrimary : Color(255, 209, 213, 219);
        switch (i) {
        case 0: DrawIconTarget(g, cx, iconCy, iconColor); break;
        case 1: DrawIconBulb(g, cx, iconCy, iconColor); break;
        case 2: DrawIconRefresh(g, cx, iconCy, iconColor); break;
        default: DrawIconPause(g, cx, iconCy, iconColor, paused); break;
        }
        const wchar_t* label = kQuickLabels[i];
        if (i == 3 && paused) {
            label = EdgeGlow_Text(L"恢复提醒", L"Resume");
        }
        const RectF labelRect(button.X, button.Y + SF(34.0f), button.Width, SF(22.0f));
        DrawTextRect(g, label, labelRect, *g_fonts.button, kColorTextPrimary,
                     StringAlignmentCenter, StringAlignmentCenter);
    }

    // Diagnostics
    DrawTextRect(g, EdgeGlow_Text(L"运行诊断", L"Diagnostics"),
                 g_layout.diagTitle, *g_fonts.section, kColorTextPrimary);
    struct DiagRow {
        const wchar_t* label;
        const wchar_t* status;
        StatusLevel level;
    };
    DiagRow rows[4];

    rows[0].label = EdgeGlow_Text(L"摄像头采集", L"Camera capture");
    if (snapshot.camera_status == static_cast<int>(CaptureStatus::SUCCESS)) {
        rows[0].status = EdgeGlow_Text(L"正常", L"Normal");
        rows[0].level = StatusLevel::Ok;
    } else if (snapshot.camera_status == static_cast<int>(CaptureStatus::DEVICE_BUSY)) {
        rows[0].status = EdgeGlow_Text(L"被占用", L"Busy");
        rows[0].level = StatusLevel::Warn;
    } else if (snapshot.camera_status < 0) {
        rows[0].status = EdgeGlow_Text(L"未采集", L"No sample");
        rows[0].level = StatusLevel::Muted;
    } else {
        rows[0].status = EdgeGlow_Text(L"异常", L"Error");
        rows[0].level = StatusLevel::Error;
    }

    rows[1].label = EdgeGlow_Text(L"姿态推理", L"Pose inference");
    if (IsMockBuild()) {
        rows[1].status = EdgeGlow_Text(L"模拟模式", L"Mock mode");
        rows[1].level = StatusLevel::Warn;
    } else if (runtime == RuntimeStatus::MODEL_ERROR) {
        rows[1].status = EdgeGlow_Text(L"模型异常", L"Model error");
        rows[1].level = StatusLevel::Error;
    } else if (runtime == RuntimeStatus::INFERENCE_ERROR) {
        rows[1].status = EdgeGlow_Text(L"推理异常", L"Inference error");
        rows[1].level = StatusLevel::Error;
    } else if (snapshot.camera_status == static_cast<int>(CaptureStatus::SUCCESS)) {
        rows[1].status = EdgeGlow_Text(L"正常", L"Normal");
        rows[1].level = StatusLevel::Ok;
    } else {
        rows[1].status = EdgeGlow_Text(L"等待中", L"Waiting");
        rows[1].level = StatusLevel::Muted;
    }

    rows[2].label = EdgeGlow_Text(L"Overlay 渲染", L"Overlay");
    if (snapshot.overlay_monitor_count <= 0) {
        rows[2].status = EdgeGlow_Text(L"未初始化", L"Not initialized");
        rows[2].level = StatusLevel::Error;
    } else if (snapshot.overlay_last_ok) {
        rows[2].status = EdgeGlow_Text(L"正常", L"Normal");
        rows[2].level = StatusLevel::Ok;
    } else {
        rows[2].status = EdgeGlow_Text(L"绘制失败", L"Render failed");
        rows[2].level = StatusLevel::Error;
    }

    wchar_t calibrationProgress[32] = {};
    (void)swprintf(calibrationProgress, 32, L"%d/5", snapshot.calibration_samples);
    rows[3].label = EdgeGlow_Text(L"坐姿校准", L"Calibration");
    switch (calibStatus) {
    case 0:  rows[3].status = EdgeGlow_Text(L"未校准", L"Not calibrated"); rows[3].level = StatusLevel::Muted; break;
    case 1:  rows[3].status = calibrationProgress; rows[3].level = StatusLevel::Warn; break;
    case 2:  rows[3].status = EdgeGlow_Text(L"成功", L"Success"); rows[3].level = StatusLevel::Ok; break;
    default: rows[3].status = EdgeGlow_Text(L"失败", L"Failed"); rows[3].level = StatusLevel::Error; break;
    }

    for (int i = 0; i < 4; ++i) {
        const RectF& row = g_layout.diagRows[i];
        DrawTextRect(g, rows[i].label,
                     RectF(row.X, row.Y, row.Width * 0.6f, row.Height),
                     *g_fonts.small, kColorTextSecondary);
        const RectF pill(row.X + row.Width - SF(78.0f),
                         row.Y + (row.Height - SF(24.0f)) * 0.5f,
                         SF(78.0f), SF(24.0f));
        DrawPill(g, pill, rows[i].status, rows[i].level);
    }

    // Secondary chips
    static const wchar_t* const kChipLabels[kChipCount] = {
        EdgeGlow_Text(L"导出诊断", L"Export diag"),
        EdgeGlow_Text(L"打开日志", L"Open logs"),
        EdgeGlow_Text(L"姿态预览", L"Pose preview"),
        nullptr,
        EdgeGlow_Text(L"支持捐赠", L"Donate"),
        L"GitHub Star"
    };
    wchar_t levelLabel[48];
    swprintf(levelLabel, 48, EdgeGlow_Text(L"日志: %ls", L"Log: %ls"),
             Log_GetLevelName());
    for (int i = 0; i < kChipCount; ++i) {
        const bool hovered = (g_hoverIndex == kHitChipBase + i);
        FillRoundRect(g, g_layout.chips[i], SF(8.0f),
                      hovered ? kColorCardHover : kColorCard);
        DrawRoundRect(g, g_layout.chips[i], SF(8.0f),
                      hovered ? kColorCardHoverBorder : kColorCardBorder, 1.0f);
        DrawTextRect(g, i == 3 ? levelLabel : kChipLabels[i], g_layout.chips[i],
                     *g_fonts.chip,
                     hovered ? kColorTextPrimary : kColorTextSecondary,
                     StringAlignmentCenter, StringAlignmentCenter);
    }

    // Today's work statistics (per-natural-day aggregation)
    DrawTextRect(g, EdgeGlow_Text(L"今日概览", L"Today"),
                 g_layout.statsTitle, *g_fonts.section, kColorTextPrimary);
    if (g_state != nullptr) {
        AcquireSRWLockShared(&g_state->telemetry_lock);
        const float workSec = g_state->today_work_sec;
        const float restSec = g_state->today_rest_sec;
        const float poorSec = g_state->today_poor_sec;
        const float streakSec = g_state->current_streak_sec;
        const float longestSec = g_state->longest_streak_sec;
        const uint32_t reminders = g_state->today_reminders;
        ReleaseSRWLockShared(&g_state->telemetry_lock);

        const auto formatDuration = [](float sec, wchar_t* out, size_t cap) {
            const int total = sec > 0.0f ? static_cast<int>(sec + 0.5f) : 0;
            const int hours = total / 3600;
            const int mins = (total % 3600) / 60;
            if (hours > 0) {
                (void)swprintf(out, cap,
                               EdgeGlow_Text(L"%d 小时 %d 分", L"%d hr %d min"),
                               hours, mins);
            } else {
                (void)swprintf(out, cap,
                               EdgeGlow_Text(L"%d 分", L"%d min"), mins);
            }
        };
        wchar_t workText[48], restText[48], streakText[48], longestText[48];
        formatDuration(workSec, workText, 48);
        formatDuration(restSec, restText, 48);
        formatDuration(streakSec, streakText, 48);
        formatDuration(longestSec, longestText, 48);
        const int poorPct = workSec > 0.0f
                                ? static_cast<int>(poorSec / workSec * 100.0f + 0.5f)
                                : 0;

        wchar_t line1[160], line2[160];
        (void)swprintf(line1, 160,
                       EdgeGlow_Text(L"累计工作 %ls · 当前连续 %ls · 最长连续 %ls",
                                     L"Worked %ls · Streak %ls · Best %ls"),
                       workText, streakText, longestText);
        (void)swprintf(line2, 160,
                       EdgeGlow_Text(L"休息 %ls · 提醒 %u 次 · 不良姿态 %d%%",
                                     L"Rest %ls · Reminders %u · Poor posture %d%%"),
                       restText, reminders, poorPct);
        DrawTextRect(g, line1, g_layout.statsLine1, *g_fonts.small, kColorTextSecondary);
        DrawTextRect(g, line2, g_layout.statsLine2, *g_fonts.small, kColorTextSecondary);
    }

    // Recent logs
    DrawTextRect(g, EdgeGlow_Text(L"最近运行日志", L"Recent logs"),
                 g_layout.logTitle, *g_fonts.section, kColorTextPrimary);
    LogRecentEntry entries[4] = {};
    const int entryCount = Log_GetRecentEntries(entries, 4);
    const float lineHeight = g_layout.logArea.Height / 4.0f;
    for (int i = 0; i < 4; ++i) {
        if (i >= entryCount) {
            break;
        }
        const RectF lineRect(g_layout.logArea.X,
                             g_layout.logArea.Y + static_cast<float>(i) * lineHeight,
                             g_layout.logArea.Width, lineHeight);
        wchar_t timeBuffer[16];
        swprintf(timeBuffer, 16, L"%02u:%02u:%02u",
                 entries[i].hour, entries[i].minute, entries[i].second);
        DrawTextRect(g, timeBuffer,
                     RectF(lineRect.X, lineRect.Y, SF(68.0f), lineRect.Height),
                     *g_fonts.log, kColorTextMuted);
        DrawTextRect(g, entries[i].message,
                     RectF(lineRect.X + SF(72.0f), lineRect.Y,
                           lineRect.Width - SF(72.0f), lineRect.Height),
                     *g_fonts.log, kColorTextSecondary);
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

    // 加载 48x48 品牌图标，高 DPI 下由 GDI+ 高质量缩放绘制。
    if (g_instance != nullptr) {
        HICON raw = reinterpret_cast<HICON>(
            LoadImageW(g_instance, MAKEINTRESOURCEW(IDI_APP_ICON),
                       IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
        if (raw != nullptr) {
            g_headerIconHandle = raw;
            g_headerIcon = Bitmap::FromHICON(raw);
        }
    }

    g_fonts.title = MakeFont(20, FontStyleBold);
    g_fonts.score = MakeFont(38, FontStyleBold);
    g_fonts.section = MakeFont(15, FontStyleBold);
    g_fonts.cardLabel = MakeFont(11, FontStyleRegular);
    g_fonts.cardValue = MakeFont(16, FontStyleBold);
    g_fonts.button = MakeFont(13, FontStyleRegular);
    g_fonts.small = MakeFont(13, FontStyleRegular);
    g_fonts.pill = MakeFont(11, FontStyleBold);
    g_fonts.log = MakeFont(11, FontStyleRegular);
    g_fonts.chip = MakeFont(11, FontStyleRegular);
    return true;
}

void DestroyPanelResources()
{
    delete g_fonts.title;      g_fonts.title = nullptr;
    delete g_fonts.score;      g_fonts.score = nullptr;
    delete g_fonts.section;    g_fonts.section = nullptr;
    delete g_fonts.cardLabel;  g_fonts.cardLabel = nullptr;
    delete g_fonts.cardValue;  g_fonts.cardValue = nullptr;
    delete g_fonts.button;     g_fonts.button = nullptr;
    delete g_fonts.small;      g_fonts.small = nullptr;
    delete g_fonts.pill;       g_fonts.pill = nullptr;
    delete g_fonts.log;        g_fonts.log = nullptr;
    delete g_fonts.chip;       g_fonts.chip = nullptr;
    delete g_family;           g_family = nullptr;
    delete g_headerIcon;       g_headerIcon = nullptr;
    if (g_headerIconHandle != nullptr) {
        (void)DestroyIcon(g_headerIconHandle);
        g_headerIconHandle = nullptr;
    }
    delete g_backbuffer;       g_backbuffer = nullptr;
    g_backW = 0;
    g_backH = 0;
}

// ---------------- Interaction ----------------

int FindHitIndex(POINT pt)
{
    for (int i = 0; i < static_cast<int>(g_hits.size()); ++i) {
        if (PtInRect(&g_hits[static_cast<size_t>(i)].rect, pt)) {
            return i;
        }
    }
    return -1;
}

void HandleHit(int index)
{
    if (index < 0 || index >= static_cast<int>(g_hits.size())) {
        return;
    }
    const HitTarget& hit = g_hits[static_cast<size_t>(index)];
    if (hit.kind == HitKind::Close) {
        ShowWindow(g_hwnd, SW_HIDE);
        return;
    }
    if (hit.kind == HitKind::Command && g_commandTarget != nullptr) {
        UINT command = hit.command;
        if (command == kPauseToggleCommand) {
            command = Tray_IsUserPaused() ? EG_CMD_RESUME : EG_CMD_PAUSE_30;
        }
        (void)PostMessageW(g_commandTarget, WM_COMMAND, MAKEWPARAM(command, 0), 0);
    }
}

LRESULT CALLBACK StatusWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE: {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        if (width > 0 && height > 0) {
            BuildLayout(width, height);
            const int radius = S(16);
            HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                             radius * 2, radius * 2);
            if (region != nullptr) {
                (void)SetWindowRgn(hwnd, region, TRUE);
            }
            g_hoverIndex = -1;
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
        if (wParam == kPanelTimerId) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SHOWWINDOW:
        if (wParam != 0) {
            if (!g_timerActive) {
                (void)SetTimer(hwnd, kPanelTimerId, kPanelTimerMs, nullptr);
                g_timerActive = true;
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        } else if (g_timerActive) {
            (void)KillTimer(hwnd, kPanelTimerId);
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
        const int hit = FindHitIndex(pt);
        if (hit != g_hoverIndex) {
            g_hoverIndex = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }

    case WM_MOUSELEAVE:
        g_trackingLeave = false;
        if (g_hoverIndex != -1) {
            g_hoverIndex = -1;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && g_hoverIndex >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;

    case WM_LBUTTONUP: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HandleHit(FindHitIndex(pt));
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
        const RECT closeRect = ToRect(g_layout.closeButton);
        if (PtInRect(&closeRect, pt)) {
            return HTCLIENT;
        }
        if (pt.y >= 0 && pt.y < S(64) && pt.x >= 0) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }

    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        if (g_timerActive) {
            (void)KillTimer(hwnd, kPanelTimerId);
            g_timerActive = false;
        }
        DestroyPanelResources();
        g_hwnd = nullptr;
        return 0;

    default:
        break;
    }
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

} // namespace

bool StatusWindow_Init(HINSTANCE hInstance, SharedState* state, HWND commandTarget)
{
    g_instance = hInstance;
    g_state = state;
    g_commandTarget = commandTarget;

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
        LOG_ERROR(L"StatusWindow: failed to create fonts/font family");
        return false;
    }

    WNDCLASSEXW windowClass = {};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = StatusWndProc;
    windowClass.hInstance = hInstance;
    windowClass.hIcon = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_APP_ICON));
    windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    windowClass.lpszClassName = kStatusClass;
    if (RegisterClassExW(&windowClass) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        LOG_ERROR(L"StatusWindow: RegisterClassExW failed");
        DestroyPanelResources();
        return false;
    }

    const int width = S(kBaseW);
    const int height = S(kBaseH);
    const int x = workArea.left + ((workArea.right - workArea.left) - width) / 2;
    const int y = workArea.top + ((workArea.bottom - workArea.top) - height) / 2;

    g_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kStatusClass,
                             EdgeGlow_Text(L"EdgeGlow 状态与调试面板",
                                           L"EdgeGlow status and diagnostics"),
                             WS_POPUP, x, y, width, height,
                             nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        LOG_ERROR(L"StatusWindow: CreateWindowExW failed");
        DestroyPanelResources();
        return false;
    }

    BuildLayout(width, height);
    const int radius = S(16);
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                     radius * 2, radius * 2);
    if (region != nullptr) {
        (void)SetWindowRgn(g_hwnd, region, TRUE);
    }
    LOG_INFO(L"Status window created (scale=%.2f)", g_scale);
    return true;
}

void StatusWindow_Show()
{
    if (g_hwnd == nullptr) {
        return;
    }
    ShowWindow(g_hwnd, SW_SHOW);
    SetForegroundWindow(g_hwnd);
    InvalidateRect(g_hwnd, nullptr, FALSE);
}

void StatusWindow_Shutdown()
{
    if (g_hwnd != nullptr) {
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
    }
    DestroyPanelResources();
    g_state = nullptr;
    g_commandTarget = nullptr;
}
