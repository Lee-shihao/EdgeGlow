#pragma once

#include <string>

#include "shared_state.h"

// 构造供状态面板显示和诊断包导出的完整诊断文本。
std::wstring BuildDiagnosticsText(SharedState* state);
