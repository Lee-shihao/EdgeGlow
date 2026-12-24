#pragma once
#include "presence.h"
#define EG_SAMPLE_DEFAULT_INTERVAL_SEC 5
#define EG_SAMPLE_AWAY_INTERVAL_SEC 30
#define EG_SAMPLE_INPUT_IDLE_MS 300000UL
#define EG_SAMPLE_IDLE_INTERVAL_SEC 15
// 仅保留双帧工具接口；生产使用单帧周期采样。
#define EG_SAMPLE_PAIR_HOLD_MS 3000U
static inline int SamplePolicy_NextIntervalSec(int base, PresenceState confirmed, unsigned long idle)
{
    if(base<=0) base=EG_SAMPLE_DEFAULT_INTERVAL_SEC;
    if(base>30) base=30;
    // 输入恢复后立即恢复基础节律；不把输入本身当作人体或休息证据。
    if(confirmed==PRESENCE_UNKNOWN || idle<10000UL) return base;
    if(confirmed==PRESENCE_ABSENT) return EG_SAMPLE_AWAY_INTERVAL_SEC;
    return idle>=EG_SAMPLE_INPUT_IDLE_MS && base<EG_SAMPLE_IDLE_INTERVAL_SEC ?
           EG_SAMPLE_IDLE_INTERVAL_SEC : base;
}
