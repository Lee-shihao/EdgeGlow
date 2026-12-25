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
#include <string>

using namespace Gdiplus;

namespace {

const wchar_t* kStatusClass = L"EdgeGlowStatusWindow";
const UINT kPanelTimerId = 3001;
const UINT kPanelTimerMs = 1000;
const int kBaseW = 680;
const int kBaseH = 860;
const UINT kPauseToggleCommand = 0xFFFFu;
const UINT kColorBaseCommand = 0xFFF0u;
const UINT kMotionCommand = 0xFFF3u;
const UINT kRhythmWorkMinusCommand = 0xFFF4u;
const UINT kRhythmWorkPlusCommand = 0xFFF5u;
const UINT kRhythmRestMinusCommand = 0xFFF6u;
const UINT kRhythmRestPlusCommand = 0xFFF7u;
const int kRhythmWorkStepMin = 5;
const int kRhythmRestStepMin = 5;
const int kGlowColors[] = {0xE88977, 0xD9AD65, 0x6BBDB4};

const int kHitChipBase = 4;
const int kHitClose = 10;
const int kHitColorBase = kHitClose + 1;
const int kHitMotion = kHitColorBase + 3;
const int kHitWorkMinus = kHitMotion + 1;
const int kHitWorkPlus = kHitWorkMinus + 1;
const int kHitRestMinus = kHitWorkPlus + 1;
const int kHitRestPlus = kHitRestMinus + 1;

const Color kColorBgTop(255, 26, 32, 42);
const Color kColorBgBottom(255, 18, 23, 31);
const Color kColorCard(255, 33, 41, 53);
const Color kColorCardBorder(255, 46, 56, 70);
const Color kColorCardHover(255, 34, 38, 48);
const Color kColorCardHoverBorder(255, 153, 119, 104);
const Color kColorTextPrimary(255, 243, 244, 246);
const Color kColorTextSecondary(255, 156, 163, 175);
const Color kColorTextMuted(255, 137, 148, 164);
const Color kColorAccentA(255, 232, 137, 119);
const Color kColorAccentB(255, 217, 173, 101);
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
    RectF quickButtons[4];
    RectF healthLine;
    RectF calibrationLine;
    RectF rhythmLabel;
    RectF rhythmWork;
    RectF rhythmRest;
    RectF rhythmHint;
    RectF reminderTitle;
    RectF swatches[3];
    RectF motionButton;
    RectF chips[kChipCount];
    RectF statsTitle;
    RectF statsCards[3];
    RectF logTitle;
    RectF logArea;
    RectF logScroll;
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
HWND g_logEdit = nullptr;
HFONT g_logFont = nullptr;
HBRUSH g_logBrush = nullptr;
WNDPROC g_logProc = nullptr;
std::wstring g_logText;
bool g_logDragging = false;
int g_logDragOffset = 0;
bool g_logScrollHot = false;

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
    g_layout = PanelLayout{};
    const float m = SF(28), gap = SF(12), w = width - 2*m;
    auto row = [&](float y, float h) { return RectF(m, SF(y), w, SF(h)); };
    g_layout.headerIcon = RectF(m, SF(24), SF(32), SF(32));
    const float titleW = std::max(SF(110), MeasureTextWidth(L"EdgeGlow", *g_fonts.title) + SF(8));
    g_layout.headerTitle = RectF(m + SF(44), SF(24), titleW, SF(36));
    g_layout.headerVersion = RectF(g_layout.headerTitle.GetRight()+SF(8), SF(26), SF(80), SF(32));
    g_layout.closeButton = RectF(width-m-SF(28), SF(28), SF(28), SF(28));
    g_layout.statusPill = RectF(g_layout.closeButton.X-SF(98), SF(28), SF(84), SF(28));
    g_layout.scoreText = row(82, 56);
    g_layout.scoreLabel = row(144, 26);
    g_layout.progressBar = row(180, 6);
    const float cardW = (w-3*gap)/4;
    for (int i=0; i<4; ++i) {
        g_layout.cards[i] = RectF(m+i*(cardW+gap), SF(208), cardW, SF(70));
        g_layout.quickButtons[i] = RectF(m+i*(cardW+gap), SF(294), cardW, SF(54));
    }
    g_layout.statsTitle = row(374, 24);
    for (int i=0; i<3; ++i)
        g_layout.statsCards[i] = RectF(m+i*(w+gap)/3, SF(408), (w-2*gap)/3, SF(60));
    g_layout.healthLine = row(480, 24);
    g_layout.calibrationLine = row(508, 24);
    // 节律设置行（工作/休息分钟数，+- 调整；默认 50/10）。
    g_layout.rhythmLabel = RectF(m, SF(548), SF(60), SF(32));
    g_layout.rhythmWork = RectF(m + SF(64), SF(548), SF(188), SF(32));
    g_layout.rhythmRest = RectF(g_layout.rhythmWork.GetRight() + SF(10), SF(548), SF(188), SF(32));
    g_layout.rhythmHint = RectF(g_layout.rhythmRest.GetRight() + SF(10), SF(548),
                                width - m - (g_layout.rhythmRest.GetRight() + SF(10)), SF(32));
    g_layout.reminderTitle = RectF(m, SF(590), SF(90), SF(32));
    for (int i=0; i<3; ++i)
        g_layout.swatches[i] = RectF(m+SF(96+i*48), SF(590), SF(36), SF(32));
    g_layout.motionButton = RectF(width-m-SF(230), SF(590), SF(230), SF(32));
    g_layout.logTitle = row(640, 24);
    g_layout.logArea = row(674, 116);
    g_layout.logScroll = RectF(g_layout.logArea.X + g_layout.logArea.Width - SF(10),
                               g_layout.logArea.Y + SF(8), SF(6),
                               g_layout.logArea.Height - SF(16));
    const float chipW = (w-5*SF(8))/6;
    for (int i=0; i<kChipCount; ++i)
        g_layout.chips[i] = RectF(m+i*(chipW+SF(8)), height-SF(48), chipW, SF(28));
    g_hits.clear();
    for (int i=0; i<4; ++i)
        g_hits.push_back({HitKind::Command, ToRect(g_layout.quickButtons[i]), kQuickCommands[i]});
    for (int i=0; i<kChipCount; ++i)
        g_hits.push_back({HitKind::Command, ToRect(g_layout.chips[i]), kChipCommands[i]});
    g_hits.push_back({HitKind::Close, ToRect(g_layout.closeButton), 0});
    for (int i=0; i<3; ++i)
        g_hits.push_back({HitKind::Command, ToRect(g_layout.swatches[i]), kColorBaseCommand+static_cast<UINT>(i)});
    g_hits.push_back({HitKind::Command, ToRect(g_layout.motionButton), kMotionCommand});
    {
        const float stepW = SF(30);
        g_hits.push_back({HitKind::Command,
                          ToRect(RectF(g_layout.rhythmWork.X, g_layout.rhythmWork.Y, stepW, g_layout.rhythmWork.Height)),
                          kRhythmWorkMinusCommand});
        g_hits.push_back({HitKind::Command,
                          ToRect(RectF(g_layout.rhythmWork.GetRight()-stepW, g_layout.rhythmWork.Y, stepW, g_layout.rhythmWork.Height)),
                          kRhythmWorkPlusCommand});
        g_hits.push_back({HitKind::Command,
                          ToRect(RectF(g_layout.rhythmRest.X, g_layout.rhythmRest.Y, stepW, g_layout.rhythmRest.Height)),
                          kRhythmRestMinusCommand});
        g_hits.push_back({HitKind::Command,
                          ToRect(RectF(g_layout.rhythmRest.GetRight()-stepW, g_layout.rhythmRest.Y, stepW, g_layout.rhythmRest.Height)),
                          kRhythmRestPlusCommand});
    }
    if (g_logEdit) {
        RECT r=ToRect(g_layout.logArea);
        // 右侧留出 12px 给自绘滚动条（与面板深色风格一致），不再使用系统滚动条。
        SetWindowPos(g_logEdit, nullptr, r.left+S(10), r.top+S(7), r.right-r.left-S(24), r.bottom-r.top-S(14), SWP_NOZORDER|SWP_NOACTIVATE);
    }
}

// ---------------- Log scroll (custom dark scrollbar) ----------------

struct LogScrollState {
    int firstVisible = 0;
    int totalLines = 1;
    int visibleLines = 1;
};

LogScrollState GetLogScrollState()
{
    LogScrollState state;
    if (g_logEdit == nullptr) {
        return state;
    }
    state.firstVisible = static_cast<int>(SendMessageW(g_logEdit, EM_GETFIRSTVISIBLELINE, 0, 0));
    state.totalLines = std::max(1, static_cast<int>(SendMessageW(g_logEdit, EM_GETLINECOUNT, 0, 0)));
    RECT rc = {};
    GetClientRect(g_logEdit, &rc);
    int lineHeight = std::max(1, S(16));
    HDC dc = GetDC(g_logEdit);
    if (dc != nullptr) {
        HGDIOBJ old = SelectObject(dc, g_logFont);
        TEXTMETRICW tm = {};
        if (GetTextMetricsW(dc, &tm) && tm.tmHeight > 0) {
            lineHeight = tm.tmHeight + tm.tmExternalLeading;
        }
        SelectObject(dc, old);
        ReleaseDC(g_logEdit, dc);
    }
    if (lineHeight < 1) {
        lineHeight = 1;
    }
    state.visibleLines = std::max(1, static_cast<int>(rc.bottom - rc.top) / lineHeight);
    return state;
}

void ComputeLogThumb(const LogScrollState& state, const RECT& track, int* outY, int* outH)
{
    const int trackH = std::max(1, static_cast<int>(track.bottom - track.top));
    const int total = std::max(1, state.totalLines);
    const int visible = std::min(total, std::max(1, state.visibleLines));
    int thumbH = static_cast<int>(static_cast<double>(trackH) * visible / total);
    thumbH = std::clamp(thumbH, std::min(trackH, S(22)), trackH);
    const int travel = std::max(0, trackH - thumbH);
    const int first = std::clamp(state.firstVisible, 0, std::max(0, total - visible));
    const int thumbY = (total - visible) <= 0
                           ? 0
                           : static_cast<int>(static_cast<double>(travel) * first / (total - visible));
    *outY = static_cast<int>(track.top) + thumbY;
    *outH = thumbH;
}

void LogScrollTo(int firstLine)
{
    if (g_logEdit == nullptr) {
        return;
    }
    const LogScrollState state = GetLogScrollState();
    const int maxFirst = std::max(0, state.totalLines - state.visibleLines);
    const int target = std::clamp(firstLine, 0, maxFirst);
    const int current = static_cast<int>(SendMessageW(g_logEdit, EM_GETFIRSTVISIBLELINE, 0, 0));
    if (target != current) {
        SendMessageW(g_logEdit, EM_LINESCROLL, 0, target - current);
    }
    if (g_hwnd != nullptr) {
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
}

void ScrollLogByLines(int deltaLines)
{
    if (!g_logEdit) {
        return;
    }
    const int current = static_cast<int>(SendMessageW(g_logEdit, EM_GETFIRSTVISIBLELINE, 0, 0));
    LogScrollTo(current + deltaLines);
}

// Keep a selected or scrolled log still while the user reads it.
void UpdateRecentLogs()
{
    if (!g_logEdit) return;
    DWORD first=0, last=0;
    SendMessageW(g_logEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&first), reinterpret_cast<LPARAM>(&last));
    const LogScrollState before = GetLogScrollState();
    const bool atBottom = before.firstVisible >= std::max(0, before.totalLines - before.visibleLines);
    if (GetFocus()==g_logEdit && (first!=last || !atBottom)) return;
    LogRecentEntry entries[16]={};
    const int count=Log_GetRecentEntries(entries, 16);
    std::wstring text;
    for (int i=0; i<count; ++i) {
        wchar_t prefix[48];
        swprintf(prefix, 48, L"%02u:%02u:%02u  %ls  ", entries[i].hour, entries[i].minute, entries[i].second,
                 entries[i].level>=LOG_LEVEL_ERROR?L"ERROR":entries[i].level==LOG_LEVEL_WARN?L"WARN":entries[i].level==LOG_LEVEL_INFO?L"INFO":L"DEBUG");
        if (i) text+=L"\r\n\r\n";
        text+=prefix; text+=entries[i].message;
    }
    if (text==g_logText) return;
    const int top=before.firstVisible;
    SetWindowTextW(g_logEdit, text.c_str());
    g_logText=std::move(text);
    if (atBottom || GetFocus()!=g_logEdit) {
        SendMessageW(g_logEdit, EM_SETSEL, g_logText.size(), g_logText.size());
        SendMessageW(g_logEdit, EM_SCROLLCARET, 0, 0);
        const LogScrollState after = GetLogScrollState();
        LogScrollTo(std::max(0, after.totalLines - after.visibleLines));
    } else {
        SendMessageW(g_logEdit, EM_SETSEL, first, last);
        SendMessageW(g_logEdit, EM_LINESCROLL, 0, top);
    }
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

    // Lead with an actionable state; this is a work rhythm estimate, not a health score.
    const EdgeGlowConfig* rhythmConfig = Config_Get();
    const float workDurationSec = static_cast<float>(rhythmConfig->work_duration_min) * 60.0f;
    wchar_t hero[96], detail[160];
    const int minutes=std::max(0, static_cast<int>(std::ceil((100.0f-score)*workDurationSec/6000.0f)));
    if (paused) wcscpy(hero, EdgeGlow_Text(L"提醒已暂停", L"Reminders paused"));
    else if (appState==AppState::AWAY_RESTING) wcscpy(hero, EdgeGlow_Text(L"休息一下，慢慢恢复", L"Take a moment to recharge"));
    else if (g_state && g_state->reminder_active.load()) wcscpy(hero, EdgeGlow_Text(L"该起身活动一下了", L"Time to take a break"));
    else if (runtime!=RuntimeStatus::RUNNING)
        wcscpy(hero, EdgeGlow_Text(L"摄像头暂不可用", L"Camera unavailable"));
    else swprintf(hero, 96, EdgeGlow_Text(L"距休息约 %d 分钟", L"About %d min until a break"), minutes);
    DrawTextRect(g, hero, g_layout.scoreText, *g_fonts.score, kColorTextPrimary);
    swprintf(detail, 160, EdgeGlow_Text(L"工作负荷 %.0f / 100  ·  %d 分钟工作 / %d 分钟休息", L"Work load %.0f / 100  ·  %d min work / %d min rest"),
             score, rhythmConfig->work_duration_min, rhythmConfig->rest_duration_min);
    DrawTextRect(g, detail, g_layout.scoreLabel, *g_fonts.small, kColorTextSecondary);
    DrawProgressBar(g, g_layout.progressBar, score/100.0f);

    wchar_t next[32];
    if (paused) wcscpy(next, EdgeGlow_Text(L"已暂停", L"Paused"));
    else if (!snapshot.last_sample_tick_ms) wcscpy(next, EdgeGlow_Text(L"等待中", L"Waiting"));
    else if (remainingSeconds<=0) wcscpy(next, EdgeGlow_Text(L"采样中", L"Sampling"));
    else swprintf(next, 32, EdgeGlow_Text(L"%lld 秒", L"%lld sec"), remainingSeconds);
    const wchar_t* camera=EdgeGlow_Text(L"等待中", L"Waiting");
    switch (snapshot.camera_status) {
    case static_cast<int>(CaptureStatus::SUCCESS): camera=EdgeGlow_Text(L"已连接", L"Connected"); break;
    case static_cast<int>(CaptureStatus::DEVICE_BUSY): camera=EdgeGlow_Text(L"被占用", L"Busy"); break;
    case static_cast<int>(CaptureStatus::NO_CAMERA_FOUND): camera=EdgeGlow_Text(L"未找到", L"Not found"); break;
    case static_cast<int>(CaptureStatus::CAPTURE_FAILED): camera=EdgeGlow_Text(L"采集失败", L"Failed"); break;
    }
    const wchar_t* calibration=calibStatus==2?EdgeGlow_Text(L"已校准", L"Ready"):
        calibStatus==1?EdgeGlow_Text(L"进行中", L"In progress"):
        calibStatus>=3?EdgeGlow_Text(L"请重试", L"Retry"):EdgeGlow_Text(L"未校准", L"Not set");
    DrawCard(g, g_layout.cards[0], EdgeGlow_Text(L"当前状态", L"Status"), StateValueText(appState), kColorTextPrimary);
    DrawCard(g, g_layout.cards[1], EdgeGlow_Text(L"下次采样", L"Next sample"), next, kColorTextPrimary);
    DrawCard(g, g_layout.cards[2], EdgeGlow_Text(L"摄像头", L"Camera"), camera, runtime==RuntimeStatus::CAMERA_ERROR?kColorRed:kColorTextPrimary);
    DrawCard(g, g_layout.cards[3], EdgeGlow_Text(L"坐姿基准", L"Calibration"), calibration, calibStatus>=3?kColorYellow:kColorTextPrimary);

    const wchar_t* labels[4]={EdgeGlow_Text(L"校准",L"Calibrate"), EdgeGlow_Text(L"预览提醒",L"Try glow"), EdgeGlow_Text(L"重置负荷",L"Reset load"),
                             paused?EdgeGlow_Text(L"恢复提醒",L"Resume"):EdgeGlow_Text(L"暂停 30 分钟",L"Pause 30m")};
    for (int i=0; i<4; ++i) {
        const RectF& r=g_layout.quickButtons[i];
        const bool hover=g_hoverIndex==i;
        FillRoundRect(g,r,SF(10),hover?kColorCardHover:kColorCard);
        DrawRoundRect(g,r,SF(10),hover?kColorCardHoverBorder:kColorCardBorder,1);
        DrawTextRect(g,labels[i],r,*g_fonts.button,kColorTextPrimary,StringAlignmentCenter,StringAlignmentCenter);
    }
    DrawTextRect(g,EdgeGlow_Text(L"今日",L"Today"),g_layout.statsTitle,*g_fonts.section,kColorTextPrimary);
    float work=0,rest=0,streak=0;
    if (g_state) {
        AcquireSRWLockShared(&g_state->telemetry_lock);
        work=g_state->today_work_sec; rest=g_state->today_rest_sec; streak=g_state->current_streak_sec;
        ReleaseSRWLockShared(&g_state->telemetry_lock);
    }
    float durations[3]={work,rest,streak};
    const wchar_t* statLabels[3]={EdgeGlow_Text(L"累计工作",L"Worked"),EdgeGlow_Text(L"累计休息",L"Rested"),EdgeGlow_Text(L"连续工作",L"Current streak")};
    for (int i=0; i<3; ++i) {
        wchar_t text[48];
        const int min=std::max(0,static_cast<int>(durations[i]/60));
        if (min>=60) swprintf(text,48,EdgeGlow_Text(L"%d 小时 %d 分",L"%d hr %d min"),min/60,min%60);
        else swprintf(text,48,EdgeGlow_Text(L"%d 分钟",L"%d min"),min);
        DrawCard(g,g_layout.statsCards[i],statLabels[i],text,kColorTextPrimary);
    }
    const wchar_t* inference=IsMockBuild()?L"MOCK":
        runtime==RuntimeStatus::MODEL_ERROR||runtime==RuntimeStatus::INFERENCE_ERROR?EdgeGlow_Text(L"异常",L"Error"):
        snapshot.last_sample_tick_ms?EdgeGlow_Text(L"正常",L"Ready"):EdgeGlow_Text(L"等待",L"Waiting");
    wchar_t health[160];
    swprintf(health,160,EdgeGlow_Text(L"识别 %ls  ·  边缘提示 %ls  ·  仅在本机处理画面",L"Inference %ls  ·  Glow %ls  ·  Camera processed locally"),inference,
             snapshot.overlay_last_ok?EdgeGlow_Text(L"正常",L"Ready"):EdgeGlow_Text(L"等待",L"Waiting"));
    DrawTextRect(g,health,g_layout.healthLine,*g_fonts.small,kColorTextSecondary);
    wchar_t calibrationHelp[160];
    if (calibStatus==1) swprintf(calibrationHelp,160,EdgeGlow_Text(L"保持舒适坐姿 · 正在采集 %d / 5",L"Sit comfortably · Collecting %d / 5"),snapshot.calibration_samples);
    else if (calibStatus==2) wcscpy(calibrationHelp,EdgeGlow_Text(L"已保存坐姿基准；调整摄像头位置后请重新校准。",L"Baseline saved. Recalibrate after moving the camera."));
    else wcscpy(calibrationHelp,EdgeGlow_Text(L"点击“校准”，保持舒适坐姿约 8 秒。",L"Choose Calibrate and sit comfortably for about 8 seconds."));
    DrawTextRect(g,calibrationHelp,g_layout.calibrationLine,*g_fonts.small,calibStatus==1?kColorYellow:kColorTextMuted);

    // 节律设置行：工作/休息时长可在面板内直接调整（默认建议 50 / 10 分钟）。
    DrawTextRect(g,EdgeGlow_Text(L"节律",L"Rhythm"),g_layout.rhythmLabel,*g_fonts.small,kColorTextSecondary);
    const auto drawRhythmStepper = [&](const RectF& box, const wchar_t* text,
                                       int hitMinus, int hitPlus) {
        FillRoundRect(g, box, SF(9), kColorCard);
        DrawRoundRect(g, box, SF(9), kColorCardBorder, 1);
        const float bw = SF(30);
        const RectF minusRect(box.X, box.Y, bw, box.Height);
        const RectF plusRect(box.GetRight() - bw, box.Y, bw, box.Height);
        if (g_hoverIndex == hitMinus) FillRoundRect(g, minusRect, SF(9), kColorCardHover);
        if (g_hoverIndex == hitPlus) FillRoundRect(g, plusRect, SF(9), kColorCardHover);
        DrawTextRect(g, L"−", minusRect, *g_fonts.small,
                     g_hoverIndex == hitMinus ? kColorTextPrimary : kColorTextSecondary,
                     StringAlignmentCenter, StringAlignmentCenter);
        DrawTextRect(g, L"+", plusRect, *g_fonts.small,
                     g_hoverIndex == hitPlus ? kColorTextPrimary : kColorTextSecondary,
                     StringAlignmentCenter, StringAlignmentCenter);
        DrawTextRect(g, text, RectF(box.X + bw, box.Y, box.Width - 2.0f * bw, box.Height),
                     *g_fonts.small, kColorTextPrimary,
                     StringAlignmentCenter, StringAlignmentCenter);
    };
    wchar_t workText[64], restText[64];
    swprintf(workText, 64, EdgeGlow_Text(L"工作 %d 分钟", L"Work %d min"),
             rhythmConfig->work_duration_min);
    swprintf(restText, 64, EdgeGlow_Text(L"休息 %d 分钟", L"Rest %d min"),
             rhythmConfig->rest_duration_min);
    drawRhythmStepper(g_layout.rhythmWork, workText, kHitWorkMinus, kHitWorkPlus);
    drawRhythmStepper(g_layout.rhythmRest, restText, kHitRestMinus, kHitRestPlus);
    DrawTextRect(g, EdgeGlow_Text(L"建议 50 / 10", L"Suggested 50 / 10"), g_layout.rhythmHint,
                 *g_fonts.log, kColorTextMuted, StringAlignmentFar);

    DrawTextRect(g,EdgeGlow_Text(L"提醒颜色",L"Glow color"),g_layout.reminderTitle,*g_fonts.small,kColorTextSecondary);
    for (int i=0; i<3; ++i) {
        const RectF& r=g_layout.swatches[i]; const int rgb=kGlowColors[i];
        const bool selected=Config_Get()->glow_color_rgb==rgb;
        if (selected || g_hoverIndex==kHitColorBase+i) DrawRoundRect(g,r,SF(9),selected?kColorTextPrimary:kColorTextMuted,1);
        FillRoundRect(g,RectF(r.X+SF(6),r.Y+SF(6),r.Width-SF(12),r.Height-SF(12)),SF(5),Color(255,(rgb>>16)&255,(rgb>>8)&255,rgb&255));
        if (selected) {
            Pen check(Color(255,20,28,36),SF(1.5f));
            g.DrawLine(&check,r.X+SF(13),r.Y+SF(16),r.X+SF(16),r.Y+SF(19));
            g.DrawLine(&check,r.X+SF(16),r.Y+SF(19),r.X+SF(23),r.Y+SF(12));
        }
    }
    BOOL animations=TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&animations,0);
    const wchar_t* motionText=!animations?EdgeGlow_Text(L"静态提醒 · 跟随系统",L"Static glow · system setting"):
        Config_Get()->glow_motion?EdgeGlow_Text(L"缓慢呼吸  ·  点击切换",L"Slow pulse · click to switch"):
                                 EdgeGlow_Text(L"静态提醒  ·  点击切换",L"Static glow · click to switch");
    FillRoundRect(g,g_layout.motionButton,SF(9),g_hoverIndex==kHitMotion?kColorCardHover:kColorCard);
    DrawTextRect(g,motionText,g_layout.motionButton,*g_fonts.small,kColorTextPrimary,StringAlignmentCenter,StringAlignmentCenter);
    DrawTextRect(g,EdgeGlow_Text(L"记录",L"Log"),g_layout.logTitle,*g_fonts.section,kColorTextPrimary);
    DrawTextRect(g,EdgeGlow_Text(L"可选择复制 · 滚动查看",L"Select to copy · Scroll for more"),g_layout.logTitle,*g_fonts.log,kColorTextMuted,StringAlignmentFar);
    FillRoundRect(g,g_layout.logArea,SF(10),Color(255,22,28,37));
    DrawRoundRect(g,g_layout.logArea,SF(10),kColorCardBorder,1);
    if (g_logEdit != nullptr) {
        const LogScrollState scrollState = GetLogScrollState();
        if (scrollState.totalLines > scrollState.visibleLines) {
            const RectF& track = g_layout.logScroll;
            FillRoundRect(g, track, track.Width * 0.5f, Color(255, 30, 37, 48));
            const RECT trackPx = ToRect(track);
            int thumbY = 0, thumbH = 0;
            ComputeLogThumb(scrollState, trackPx, &thumbY, &thumbH);
            const bool hot = g_logDragging || g_logScrollHot;
            FillRoundRect(g, RectF(track.X, static_cast<float>(thumbY), track.Width,
                                   static_cast<float>(thumbH)),
                          track.Width * 0.5f,
                          hot ? Color(255, 152, 164, 184) : Color(255, 100, 112, 134));
        }
    }
    const wchar_t* chipLabels[6]={EdgeGlow_Text(L"导出诊断",L"Export"),EdgeGlow_Text(L"日志文件",L"Log files"),EdgeGlow_Text(L"画面预览",L"Camera"),nullptr,EdgeGlow_Text(L"支持",L"Support"),L"GitHub"};
    wchar_t level[32]; swprintf(level,32,L"%ls",Log_GetLevelName());
    for (int i=0; i<6; ++i) {
        if (g_hoverIndex==kHitChipBase+i) FillRoundRect(g,g_layout.chips[i],SF(8),kColorCardHover);
        DrawTextRect(g,i==3?level:chipLabels[i],g_layout.chips[i],*g_fonts.chip,kColorTextSecondary,StringAlignmentCenter,StringAlignmentCenter);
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
    g_fonts.score = MakeFont(32, FontStyleBold);
    g_fonts.section = MakeFont(15, FontStyleBold);
    g_fonts.cardLabel = MakeFont(12, FontStyleRegular);
    g_fonts.cardValue = MakeFont(15, FontStyleBold);
    g_fonts.button = MakeFont(13, FontStyleRegular);
    g_fonts.small = MakeFont(13, FontStyleRegular);
    g_fonts.pill = MakeFont(11, FontStyleBold);
    g_fonts.log = MakeFont(11, FontStyleRegular);
    g_fonts.chip = MakeFont(11, FontStyleRegular);
    return true;
}

void DestroyPanelResources()
{
    if (g_logFont) { DeleteObject(g_logFont); g_logFont=nullptr; }
    if (g_logBrush) { DeleteObject(g_logBrush); g_logBrush=nullptr; }
    g_logText.clear();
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
    if (hit.kind == HitKind::Command && (hit.command==kMotionCommand || (hit.command>=kColorBaseCommand && hit.command<kColorBaseCommand+3))) {
        const auto* config=Config_Get();
        const bool motion=hit.command==kMotionCommand ? !config->glow_motion : config->glow_motion;
        const int color=hit.command==kMotionCommand ? config->glow_color_rgb : kGlowColors[hit.command-kColorBaseCommand];
        if (Config_SaveGlow(color,motion)) {
            LOG_INFO(L"%ls", EdgeGlow_Text(L"提醒外观已更新",L"Glow appearance updated"));
            PostMessageW(g_commandTarget,EG_OVERLAY_REFRESH_MESSAGE,0,0);
        } else {
            LOG_WARN(L"%ls", EdgeGlow_Text(L"提醒设置保存失败",L"Could not save glow settings"));
        }
        InvalidateRect(g_hwnd,nullptr,FALSE);
        return;
    }
    if (hit.kind == HitKind::Command &&
        (hit.command == kRhythmWorkMinusCommand || hit.command == kRhythmWorkPlusCommand ||
         hit.command == kRhythmRestMinusCommand || hit.command == kRhythmRestPlusCommand)) {
        const auto* config = Config_Get();
        int work = config->work_duration_min;
        int rest = config->rest_duration_min;
        if (hit.command == kRhythmWorkMinusCommand) work -= kRhythmWorkStepMin;
        else if (hit.command == kRhythmWorkPlusCommand) work += kRhythmWorkStepMin;
        else if (hit.command == kRhythmRestMinusCommand) rest -= kRhythmRestStepMin;
        else rest += kRhythmRestStepMin;
        if (Config_SaveRhythm(work, rest)) {
            LOG_INFO(L"%ls", EdgeGlow_Text(L"节律已更新", L"Rhythm updated"));
        } else {
            LOG_WARN(L"%ls", EdgeGlow_Text(L"节律保存失败", L"Could not save rhythm"));
        }
        InvalidateRect(g_hwnd, nullptr, FALSE);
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

LRESULT CALLBACK LogWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    if (message==WM_KEYDOWN && wParam==VK_ESCAPE) { ShowWindow(g_hwnd,SW_HIDE); return 0; }
    if (message==WM_KEYDOWN && wParam=='A' && (GetKeyState(VK_CONTROL)&0x8000)) {
        SendMessageW(hwnd,EM_SETSEL,0,-1); return 0;
    }
    if (message == WM_MOUSEWHEEL) {
        const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
        if (delta != 0) {
            ScrollLogByLines(-(delta / WHEEL_DELTA) * 3);
        }
        return 0;
    }
    const LRESULT result = CallWindowProcW(g_logProc,hwnd,message,wParam,lParam);
    if (g_hwnd != nullptr &&
        (message == WM_KEYDOWN || message == WM_KEYUP || message == WM_CHAR ||
         message == WM_LBUTTONUP || message == WM_PASTE || message == WM_CLEAR)) {
        InvalidateRect(g_hwnd, nullptr, FALSE);
    }
    return result;
}

LRESULT CALLBACK StatusWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
        if (reinterpret_cast<HWND>(lParam)==g_logEdit) {
            SetTextColor(reinterpret_cast<HDC>(wParam),RGB(185,195,209));
            SetBkColor(reinterpret_cast<HDC>(wParam),RGB(22,28,37));
            return reinterpret_cast<LRESULT>(g_logBrush);
        }
        break;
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
            UpdateRecentLogs();
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SHOWWINDOW:
        if (wParam != 0) {
            UpdateRecentLogs();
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

    case WM_MOUSEWHEEL: {
        POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hwnd, &pt);
        const RECT logRect = ToRect(g_layout.logArea);
        if (PtInRect(&logRect, pt) && g_logEdit != nullptr) {
            const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
            if (delta != 0) {
                ScrollLogByLines(-(delta / WHEEL_DELTA) * 3);
            }
            return 0;
        }
        break;
    }

    case WM_MOUSEMOVE: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        if (g_logDragging) {
            RECT track = ToRect(g_layout.logScroll);
            const LogScrollState st = GetLogScrollState();
            int thumbY = 0, thumbH = 0;
            ComputeLogThumb(st, track, &thumbY, &thumbH);
            const int travel = std::max(0, static_cast<int>(track.bottom - track.top) - thumbH);
            const int maxFirst = std::max(0, st.totalLines - st.visibleLines);
            int offset = pt.y - g_logDragOffset - static_cast<int>(track.top);
            offset = std::clamp(offset, 0, travel);
            const int first = travel <= 0 ? 0
                                          : static_cast<int>(static_cast<double>(maxFirst) * offset / travel);
            LogScrollTo(first);
            return 0;
        }
        {
            RECT scrollTrack = ToRect(g_layout.logScroll);
            RECT hot = scrollTrack;
            hot.left -= S(4);
            hot.right += S(4);
            const bool overScroll = PtInRect(&hot, pt) != FALSE;
            if (overScroll != g_logScrollHot) {
                g_logScrollHot = overScroll;
                InvalidateRect(hwnd, nullptr, FALSE);
            }
        }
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
        if (g_hoverIndex != -1 || g_logScrollHot) {
            g_hoverIndex = -1;
            g_logScrollHot = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT && g_hoverIndex >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return TRUE;
        }
        break;

    case WM_LBUTTONDOWN: {
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT track = ToRect(g_layout.logScroll);
        RECT hot = track;
        hot.left -= S(4);
        hot.right += S(4);
        if (PtInRect(&hot, pt) && g_logEdit != nullptr) {
            const LogScrollState st = GetLogScrollState();
            if (st.totalLines > st.visibleLines) {
                int thumbY = 0, thumbH = 0;
                ComputeLogThumb(st, track, &thumbY, &thumbH);
                if (pt.y >= thumbY && pt.y < thumbY + thumbH) {
                    g_logDragging = true;
                    g_logDragOffset = pt.y - thumbY;
                    (void)SetCapture(hwnd);
                } else {
                    const int page = std::max(1, st.visibleLines - 1);
                    LogScrollTo(st.firstVisible + (pt.y < thumbY ? -page : page));
                }
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        }
        break;
    }

    case WM_LBUTTONUP: {
        if (g_logDragging) {
            g_logDragging = false;
            (void)ReleaseCapture();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        const POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        HandleHit(FindHitIndex(pt));
        return 0;
    }

    case WM_CAPTURECHANGED:
        if (g_logDragging) {
            g_logDragging = false;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;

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
        g_logEdit=nullptr;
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

    g_hwnd = CreateWindowExW(WS_EX_APPWINDOW, kStatusClass,
                             EdgeGlow_Text(L"EdgeGlow 状态",
                                           L"EdgeGlow Status"),
                             WS_POPUP | WS_CLIPCHILDREN, x, y, width, height,
                             nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        LOG_ERROR(L"StatusWindow: CreateWindowExW failed");
        DestroyPanelResources();
        return false;
    }

    g_logFont=CreateFontW(-S(12),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Microsoft YaHei UI");
    g_logBrush=CreateSolidBrush(RGB(22,28,37));
    // 不使用系统滚动条：由面板自绘深色滚动条（见 Render / WM_LBUTTONDOWN）。
    g_logEdit=CreateWindowExW(0,L"EDIT",L"",WS_CHILD|WS_VISIBLE|WS_TABSTOP|ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL,
                            0,0,1,1,g_hwnd,reinterpret_cast<HMENU>(100),hInstance,nullptr);
    if (!g_logEdit || !g_logFont || !g_logBrush) {
        LOG_ERROR(L"Failed to create log view");
        StatusWindow_Shutdown(); return false;
    }
    SendMessageW(g_logEdit,WM_SETFONT,reinterpret_cast<WPARAM>(g_logFont),TRUE);
    SendMessageW(g_logEdit,EM_SETLIMITTEXT,32768,0);
    g_logProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(g_logEdit,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(LogWndProc)));
    BuildLayout(width, height);
    const int radius = S(16);
    HRGN region = CreateRoundRectRgn(0, 0, width + 1, height + 1,
                                     radius * 2, radius * 2);
    if (region != nullptr) {
        (void)SetWindowRgn(g_hwnd, region, TRUE);
    }
    LOG_DEBUG(L"Status window created (scale=%.2f)", g_scale);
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
