#ifndef EDGEGLOW_FATIGUE_FSM_H
#define EDGEGLOW_FATIGUE_FSM_H

#include "posture.h"
#include "presence.h"

#include <stdbool.h>

// 内置久坐节律（工效学 30–60 分钟连续坐姿上限内取 50 分钟；
// 10 分钟有效休息使工作负荷完整清零，工作/恢复速率 5:1）。固定协议值，不开放配置覆盖。
#define EG_WORK_DURATION_SEC 3000
#define EG_REST_DURATION_SEC 600

// 连续确认样本数：默认 8 秒采样，两次确认约需 8～16 秒。
#define EG_AWAY_CONFIRM_SAMPLES 2
#define EG_RETURN_CONFIRM_SAMPLES 2

// 提醒迟滞：达到触发阈值后提醒保持激活，直到负荷降到解除阈值以下。
#define EG_REMINDER_TRIGGER_LOAD 100.0f
#define EG_REMINDER_RELEASE_LOAD 60.0f

#ifdef __cplusplus
extern "C" {
#endif

typedef enum FsmState {
    FSM_NORMAL_WORK = 0,
    FSM_SLOUCHING = 1,
    FSM_AWAY_RESTING = 2
} FsmState;

typedef struct WorkLoad {
    float work_load;        // 基础工作负荷（100 = 提醒阈值，不是医学意义上的疲劳百分比）
    float posture_load;     // 姿态附加负荷（独立于基础工作负荷，当前不对基础计时产生影响）
    bool  reminder_active;  // 工作休息提醒（带迟滞）
    bool  reminder_fired;   // 本次更新是否触发新一轮提醒（上升沿）
} WorkLoad;

typedef struct FatigueFSM {
    float fatigue_score;       // 与 work_load 同值；保留字段名供状态持久化与诊断
    float work_duration_sec;
    float rest_duration_sec;
    WorkLoad load;

    // 独立跟踪的确认计数与离席恢复时长（不复用同一个变量表达多种语义）
    int   away_sample_count;     // 连续“不在位证据”计数
    int   present_sample_count;  // 连续“在位证据”计数
    float away_elapsed_sec;      // 本次离席累计恢复时长（确认返回后才清零）

    PresenceState presence;      // 已确认的在位状态（连续 2 次证据后才切换）
    FsmState last_state;
    PostureFlags last_flags;
    bool  recovering;             // 已进入过离席恢复且尚未确认返回
} FatigueFSM;

void FatigueFSM_Init(FatigueFSM* fsm, float work_duration_sec, float rest_duration_sec);
void FatigueFSM_Reset(FatigueFSM* fsm);
void FatigueFSM_SetScore(FatigueFSM* fsm, float score);
float FatigueFSM_GetScore(const FatigueFSM* fsm);
const WorkLoad* FatigueFSM_GetLoad(const FatigueFSM* fsm);

// 采样分级（兼容旧接口）：姿态可用视为在位证据，否则不在位证据。
PresenceResult FatigueFSM_ClassifySample(const PoseDescriptor* pose, float avg_luma);

// 以单次采样证据驱动状态机与工作负荷：
//   PRESENT 证据：连续 2 次确认后切换为在位（工作负荷增长）
//   ABSENT 证据：连续 2 次确认后切换为离席（工作负荷恢复）
//   NONE 证据：中间区间，清零切换计数并保持原状态
// 姿态结果仅决定 FSM_NORMAL_WORK / FSM_SLOUCHING 与姿态附加负荷，不影响基础计时。
// dt 为采样周期（秒）。返回 false 表示入参非法。
bool FatigueFSM_Update(FatigueFSM* fsm, PresenceEvidence evidence,
                       const PostureFlags* posture, float dt, FsmState* out_state);

// 已确认的在位状态（连续确认后才会变化）。
PresenceState FatigueFSM_GetPresence(const FatigueFSM* fsm);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_FATIGUE_FSM_H */
