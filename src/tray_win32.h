#pragma once

#include <windows.h>

struct SharedState;

static const UINT EG_TRAY_MESSAGE = WM_APP + 1;

void Tray_Init(HWND hwnd, HINSTANCE hInst, SharedState* state);
void Tray_Shutdown(HWND hwnd);

void Tray_OnTrayIconMessage(HWND hwnd, LPARAM lParam);
void Tray_OnCommand(HWND hwnd, WPARAM wParam, SharedState* state);
void Tray_OnTimer(HWND hwnd, WPARAM wParam, SharedState* state);
void Tray_OnSessionChange(HWND hwnd, WPARAM wParam, SharedState* state);
bool Tray_OnPowerBroadcast(HWND hwnd, WPARAM wParam, SharedState* state);

bool Tray_IsUserPaused();
void Tray_UpdateStatusText(float score, const wchar_t* posture);
