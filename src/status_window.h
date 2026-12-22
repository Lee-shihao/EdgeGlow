#pragma once

#include <windows.h>

#include "shared_state.h"

bool StatusWindow_Init(HINSTANCE hInstance, SharedState* state, HWND commandTarget);
void StatusWindow_Show();
void StatusWindow_Shutdown();
