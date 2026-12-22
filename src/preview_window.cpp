#include "preview_window.h"

#include "logger/logger.h"

#include <objbase.h>
#include <gdiplus.h>

#include <cstdio>
#include <cwchar>

using namespace Gdiplus;

namespace {

const wchar_t* kPreviewClass = L"EdgeGlowPosePreviewWindow";
const UINT kPreviewTimerId = 4101;
const UINT kPreviewTimerMs = 100;
const int kPreviewSize = 192;
const int kWindowW = 420;
const int kWindowH = 520;

HWND g_hwnd = nullptr;
SharedState* g_state = nullptr;
Font* g_textFont = nullptr;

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

void DrawText(Graphics& g, const wchar_t* text, const RectF& rect, const Color& color)
{
    if (g_textFont == nullptr) {
        return;
    }
    SolidBrush brush(color);
    StringFormat format;
    format.SetAlignment(StringAlignmentNear);
    format.SetLineAlignment(StringAlignmentCenter);
    g.DrawString(text, -1, g_textFont, rect, &format, &brush);
}

void Render(Graphics& g, RECT client)
{
    g.SetSmoothingMode(SmoothingModeAntiAlias);
    g.SetPixelOffsetMode(PixelOffsetModeHighQuality);

    SolidBrush background(Color(255, 18, 20, 25));
    g.FillRectangle(&background, 0, 0, client.right, client.bottom);

    const RectF previewRect(20.0f, 20.0f,
                            static_cast<float>(client.right - client.left - 40),
                            static_cast<float>(client.right - client.left - 40));
    Pen border(Color(255, 55, 58, 66), 1.0f);
    g.DrawRectangle(&border, previewRect);

    if (g_state == nullptr) {
        DrawText(g, L"状态不可用", RectF(20.0f, 420.0f, 380.0f, 30.0f),
                 Color(255, 200, 80, 80));
        return;
    }

    Telemetry snapshot;
    AcquireSRWLockShared(&g_state->telemetry_lock);
    snapshot = g_state->telemetry;
    ReleaseSRWLockShared(&g_state->telemetry_lock);

    if (!snapshot.preview_valid) {
        DrawText(g, L"等待首帧采样...", RectF(20.0f, 420.0f, 380.0f, 30.0f),
                 Color(255, 156, 163, 175));
        return;
    }

    Bitmap frame(kPreviewSize, kPreviewSize, PixelFormat24bppRGB);
    CopyFrameToBitmap(snapshot.preview_frame, frame);
    g.DrawImage(&frame, previewRect);

    for (const Edge& edge : kEdges) {
        const DebugKeypoint& a = snapshot.preview_keypoints[edge.a];
        const DebugKeypoint& b = snapshot.preview_keypoints[edge.b];
        const BYTE confidence = static_cast<BYTE>(
            50 + 205.0f * (a.score < b.score ? a.score : b.score));
        Pen skeleton(Color(confidence, 90, 230, 170), 2.0f);
        g.DrawLine(&skeleton,
                   previewRect.X + a.x * previewRect.Width,
                   previewRect.Y + a.y * previewRect.Height,
                   previewRect.X + b.x * previewRect.Width,
                   previewRect.Y + b.y * previewRect.Height);
    }

    for (int i = 0; i < EG_INFERENCE_KEYPOINTS; ++i) {
        const DebugKeypoint& kp = snapshot.preview_keypoints[i];
        Color color;
        if (kp.score >= 0.5f) {
            color = Color(255, 75, 220, 130);
        } else if (kp.score >= 0.25f) {
            color = Color(255, 250, 190, 60);
        } else {
            color = Color(180, 200, 90, 90);
        }
        SolidBrush brush(color);
        const float x = previewRect.X + kp.x * previewRect.Width;
        const float y = previewRect.Y + kp.y * previewRect.Height;
        g.FillEllipse(&brush, x - 4.0f, y - 4.0f, 8.0f, 8.0f);
    }

    wchar_t footer[256];
    swprintf(footer, 256,
             L"置信度 %.2f   亮度 %.1f   推理 %.1f ms   模式 %ls",
             snapshot.avg_confidence, snapshot.avg_luma, snapshot.inference_ms,
             IsMockBuild() ? L"MOCK" : L"REAL");
    DrawText(g, footer, RectF(20.0f, 420.0f, 380.0f, 25.0f),
             Color(255, 220, 224, 230));

    wchar_t detail[256];
    swprintf(detail, 256,
             L"肩宽 %.3f  颈距 %.3f  可用 %d  在位 %d  前倾 %d  低头 %d  静止 %d",
             snapshot.shoulder_width, snapshot.neck_dy, snapshot.pose_usable ? 1 : 0,
             snapshot.present ? 1 : 0,
             snapshot.leaning ? 1 : 0, snapshot.head_down ? 1 : 0,
             snapshot.stiff ? 1 : 0);
    DrawText(g, detail, RectF(20.0f, 445.0f, 380.0f, 25.0f),
             Color(255, 156, 163, 175));
}

LRESULT CALLBACK PreviewWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    switch (message) {
    case WM_ERASEBKGND:
        return 1;
    case WM_TIMER:
        if (wParam == kPreviewTimerId) {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT client{};
        GetClientRect(hwnd, &client);
        HDC memDc = CreateCompatibleDC(hdc);
        HBITMAP memBmp = CreateCompatibleBitmap(hdc, client.right, client.bottom);
        HGDIOBJ oldBmp = SelectObject(memDc, memBmp);
        {
            Graphics g(memDc);
            Render(g, client);
        }
        BitBlt(hdc, 0, 0, client.right, client.bottom, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldBmp);
        DeleteObject(memBmp);
        DeleteDC(memDc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_DESTROY:
        if (g_hwnd == hwnd) {
            (void)KillTimer(hwnd, kPreviewTimerId);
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
    g_state = state;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PreviewWndProc;
    wc.hInstance = hInstance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPreviewClass;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        LOG_ERROR(L"Preview window: RegisterClassExW failed");
        return false;
    }

    g_textFont = new Font(L"Microsoft YaHei UI", 11.0f,
                          FontStyleRegular, UnitPixel);

    g_hwnd = CreateWindowExW(0, kPreviewClass, L"EdgeGlow 姿态预览",
                             WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, kWindowW, kWindowH,
                             nullptr, nullptr, hInstance, nullptr);
    if (g_hwnd == nullptr) {
        LOG_ERROR(L"Preview window: CreateWindowExW failed");
        delete g_textFont;
        g_textFont = nullptr;
        return false;
    }
    (void)SetTimer(g_hwnd, kPreviewTimerId, kPreviewTimerMs, nullptr);
    LOG_INFO(L"Pose preview window created");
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
    delete g_textFont;
    g_textFont = nullptr;
    g_state = nullptr;
}
