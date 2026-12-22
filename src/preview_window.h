#pragma once

#include <windows.h>

#include "shared_state.h"

bool PreviewWindow_Init(HINSTANCE hInstance, SharedState* state);
void PreviewWindow_Show();
void PreviewWindow_Shutdown();
