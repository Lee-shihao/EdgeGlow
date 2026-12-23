#ifndef EDGEGLOW_WORK_STATS_H
#define EDGEGLOW_WORK_STATS_H

#include <stdbool.h>
#include <stdint.h>

#include "presence.h"

#ifdef __cplusplus
extern "C" {
#endif

#define EG_WORK_STATS_VERSION 1u

// 连续在岗被长时间不可观测区间中断的上限（默认 8 秒采样下的 5 分钟）。
#define EG_STREAK_UNKNOWN_BREAK_SEC 300.0f

typedef struct WorkStats {
    uint32_t day_key;            // YYYYMMDD 本地日期
    uint32_t version;
    float    work_sec;           // 当日累计确认在岗工作时长
    float    rest_sec;           // 当日累计确认离开/休息时长
    float    poor_posture_sec;   // 当日不良姿态（前倾/低头/静态姿态）累计时长
    float    current_streak_sec; // 当前连续在岗时长（确认离开或长时间不可观测时中断）
    float    longest_streak_sec; // 当日最长连续在岗时长
    float    unknown_sec;        // 本次不可观测区间累计时长（用于判断连续工作段是否中断）
    float    last_score;         // 上一帧工作负荷，用于提醒上升沿检测
    uint32_t reminder_count;     // 当日提醒触发次数
    uint32_t sample_count;       // 当日采样次数（含 UNKNOWN）
    uint32_t crc32;
} WorkStats;

// 返回当前本地日期键 YYYYMMDD；失败返回 0。
uint32_t WorkStats_LocalDayKey(void);

void WorkStats_Init(WorkStats* stats);

// 跨天时归档旧数据并重置当日；若 day_key 变化返回 true。
bool WorkStats_RollDay(WorkStats* stats, uint32_t today);

// 记录一次采样。dt 单位秒；verdict 为在位状态；poor_posture 为本次是否处于不良姿态；
// reminder_fired 由 WorkLoadEngine 的提醒上升沿给出（为 false 时不会用 score 推断）。
// UNKNOWN 样本只计入 sample_count 与不可观测连续性跟踪，不计入工作或休息时长。
void WorkStats_OnSample(WorkStats* stats, float dt, PresenceState verdict,
                        bool poor_posture, float score, bool reminder_fired);

// 手动重置负荷时清零当前连续计时（不改变当日累计）。
void WorkStats_OnReset(WorkStats* stats);

// 原子持久化到 %LOCALAPPDATA%\EdgeGlow\work-stats.bin；损坏时安全忽略。
bool WorkStats_Load(WorkStats* stats);
bool WorkStats_Save(const WorkStats* stats);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_WORK_STATS_H */
