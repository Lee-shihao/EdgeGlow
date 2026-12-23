#pragma once

#include <stdint.h>

struct FatigueState {
    float fatigue_score;
    uint64_t saved_at_unix_ms;
};

uint64_t FatigueState_NowUnixMs();
float FatigueState_ApplyOfflineDecay(float score, uint64_t saved_at_ms,
                                     uint64_t now_ms, float rest_duration_sec);
bool FatigueState_Load(FatigueState* out);
bool FatigueState_Save(float score);
bool FatigueState_SaveAt(float score, uint64_t saved_at_ms);
