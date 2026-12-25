#ifndef EDGEGLOW_FATIGUE_FSM_H
#define EDGEGLOW_FATIGUE_FSM_H
#include "posture.h"
#include <stdbool.h>
// 默认节律：50 分钟工作 / 10 分钟休息（可在配置与状态面板中调整）。
#define EG_WORK_DURATION_SEC 3000
#define EG_REST_DURATION_SEC 600
#define EG_AWAY_CONFIRM_SAMPLES 2
#define EG_RETURN_CONFIRM_SAMPLES 2
#define EG_PRESENCE_CONFIRM_SEC 3.0f
#define EG_OBSERVATION_MAX_GAP_SEC 45.0f
#define EG_REMINDER_TRIGGER_LOAD 100.0f
#define EG_REMINDER_RELEASE_LOAD 60.0f
#ifdef __cplusplus
extern "C" {
#endif
typedef enum FsmState {
    FSM_NORMAL_WORK = 0, FSM_SLOUCHING = 1, FSM_AWAY_RESTING = 2,
    FSM_UNKNOWN = 6, FSM_LOW_ACTIVITY = 7
} FsmState;
typedef struct WorkLoad {
    double work_load;
    double posture_load;
    bool reminder_active;
    bool reminder_fired;
} WorkLoad;
typedef struct FatigueFSM {
    float fatigue_score;
    float work_duration_sec;
    float rest_duration_sec;
    WorkLoad load;
    int away_sample_count;
    int present_sample_count;
    float candidate_elapsed_sec;
    float away_elapsed_sec;
    PresenceState presence;
    // 统计和负荷共同消费此结算结果；仅 settled 为 true 时计入工作/休息。
    PresenceState interval_presence;
    float interval_sec;
    bool settled;                 // 本区间是否已完成确认结算（首帧/切换帧/长缺口为 false）
    PresenceEvidence last_evidence;
    bool has_observation;
    FsmState last_state;
    PostureFlags last_flags;
} FatigueFSM;
void FatigueFSM_Init(FatigueFSM* fsm, float work_duration_sec, float rest_duration_sec);
// 运行期调整工作/休息节律（秒）；非法值保持原值。
void FatigueFSM_SetDurations(FatigueFSM* fsm, float work_duration_sec, float rest_duration_sec);
void FatigueFSM_Reset(FatigueFSM* fsm);
void FatigueFSM_SetScore(FatigueFSM* fsm, float score);
float FatigueFSM_GetScore(const FatigueFSM* fsm);
const WorkLoad* FatigueFSM_GetLoad(const FatigueFSM* fsm);
PresenceState FatigueFSM_GetPresence(const FatigueFSM* fsm);
void FatigueFSM_InvalidateObservation(FatigueFSM* fsm);
// dt 是前后观测的真实时间差；首帧传 0。暂停/错误后先 Invalidate。
bool FatigueFSM_Update(FatigueFSM* fsm, PresenceEvidence evidence,
                       const PostureFlags* posture, float dt, FsmState* out_state);
#ifdef __cplusplus
}
#endif
#endif
