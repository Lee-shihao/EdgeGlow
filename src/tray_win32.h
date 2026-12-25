#pragma once

#include <windows.h>

#include "shared_state.h"

enum EdgeGlowCommand : UINT {
    EG_CMD_STATUS = 1,
    EG_CMD_CALIBRATE = 2,
    EG_CMD_TEST_GLOW = 3,
    EG_CMD_RESET = 4,
    EG_CMD_PAUSE_30 = 5,
    EG_CMD_PAUSE_60 = 6,
    EG_CMD_RESUME = 7,
    EG_CMD_AUTOSTART = 8,
    EG_CMD_EXIT = 9,
    EG_CMD_OPEN_PANEL = 10,
    EG_CMD_TEST_SOLID = 11,
    EG_CMD_OPEN_LOG_DIR = 12,
    EG_CMD_EXPORT_DIAG = 13,
    EG_CMD_CYCLE_LOG_LEVEL = 14,
    EG_CMD_SHOW_PREVIEW = 15,
    EG_CMD_DONATE = 16,
    EG_CMD_GITHUB_STAR = 17,
    EG_CMD_REPORT_BUG = 18,
    EG_CMD_CHECK_UPDATE = 19,
    EG_CMD_AUTO_UPDATE = 20,
    EG_CMD_OPEN_RELEASE = 21,
    EG_CMD_INSTALL_UPDATE = 22,
    EG_CMD_DOWNLOAD_UPDATE = 23
};

static const UINT EG_TRAY_MESSAGE = WM_APP + 1;
static const UINT EG_OVERLAY_REFRESH_MESSAGE = WM_APP + 3;
static const UINT EG_SHOW_PANEL_MESSAGE = WM_APP + 4;
static const UINT EG_SHOW_PREVIEW_MESSAGE = WM_APP + 5;
static const UINT EG_UPDATE_RESULT_MESSAGE = WM_APP + 6;

void Tray_Init(HWND hwnd, HINSTANCE hInst, SharedState* state);
void Tray_Shutdown(HWND hwnd);

void Tray_OnTrayIconMessage(HWND hwnd, LPARAM lParam);
void Tray_OnCommand(HWND hwnd, WPARAM wParam, SharedState* state);
void Tray_OnTimer(HWND hwnd, WPARAM wParam, SharedState* state);
void Tray_OnSessionChange(HWND hwnd, WPARAM wParam, SharedState* state);
bool Tray_OnPowerBroadcast(HWND hwnd, WPARAM wParam, SharedState* state);
void Tray_OnUpdateResult(HWND hwnd, WPARAM wParam, LPARAM lParam, SharedState* state);

bool Tray_IsUserPaused();
bool Tray_IsSystemSuspended();
bool Tray_ClearAutoStartCommand();
void Tray_UpdateStatusText(float score, const wchar_t* posture,
                           RuntimeStatus runtime, bool mock_mode);
