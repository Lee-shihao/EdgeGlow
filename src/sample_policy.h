#pragma once

#include "presence.h"

// 采样节律策略：
//   - 在岗基准周期：SampleIntervalSec（默认 5 秒）。每个周期打开一次摄像头，
//     会话内先抓第 1 帧，保持会话 EG_SAMPLE_PAIR_HOLD_MS 后抓第 2 帧，
//     两帧作为“连续两次证据”直接交给状态机确认，无需两次重新打开摄像头。
//   - 已确认离位：降频到 EG_SAMPLE_AWAY_INTERVAL_SEC（减少无意义的相机开启）。
//   - 在位但长时间无键鼠输入：降频到 EG_SAMPLE_IDLE_INTERVAL_SEC。
//   - 锁屏 / 暂停 / 会议（已有逻辑）：不采样。
#define EG_SAMPLE_DEFAULT_INTERVAL_SEC 5
#define EG_SAMPLE_AWAY_INTERVAL_SEC 30
#define EG_SAMPLE_INPUT_IDLE_MS 300000UL
#define EG_SAMPLE_IDLE_INTERVAL_SEC 15
#define EG_SAMPLE_PAIR_HOLD_MS 3000U

// 返回下一个采样周期的秒数。
// base_interval_sec 为配置的基础周期；confirmed 为已确认的在位状态；
// input_idle_ms 为距离最近一次键盘/鼠标输入的毫秒数。
static inline int SamplePolicy_NextIntervalSec(int base_interval_sec,
                                               PresenceState confirmed,
                                               unsigned long input_idle_ms)
{
    int base = base_interval_sec > 0 ? base_interval_sec : EG_SAMPLE_DEFAULT_INTERVAL_SEC;
    if (confirmed == PRESENCE_ABSENT) {
        return base > EG_SAMPLE_AWAY_INTERVAL_SEC ? base : EG_SAMPLE_AWAY_INTERVAL_SEC;
    }
    if (input_idle_ms >= (unsigned long)EG_SAMPLE_INPUT_IDLE_MS) {
        return base > EG_SAMPLE_IDLE_INTERVAL_SEC ? base : EG_SAMPLE_IDLE_INTERVAL_SEC;
    }
    return base;
}
