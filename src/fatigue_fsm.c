#include "fatigue_fsm.h"
#include <math.h>
#include <string.h>
static double nonnegative(double v) { return isfinite(v) && v > 0.0 ? v : 0.0; }
void FatigueFSM_Init(FatigueFSM* fsm, float work, float rest)
{
    if (!fsm) return;
    memset(fsm, 0, sizeof(*fsm));
    fsm->work_duration_sec = isfinite(work) && work > 1.0f ? work : EG_WORK_DURATION_SEC;
    fsm->rest_duration_sec = isfinite(rest) && rest > 1.0f ? rest : EG_REST_DURATION_SEC;
    fsm->presence = fsm->interval_presence = PRESENCE_ABSENT;
    fsm->last_state = FSM_AWAY_RESTING;
}
void FatigueFSM_Reset(FatigueFSM* fsm)
{
    if (fsm) FatigueFSM_Init(fsm, fsm->work_duration_sec, fsm->rest_duration_sec);
}
void FatigueFSM_SetDurations(FatigueFSM* fsm, float work, float rest)
{
    if (!fsm) return;
    if (isfinite(work) && work > 1.0f) fsm->work_duration_sec = work;
    if (isfinite(rest) && rest > 1.0f) fsm->rest_duration_sec = rest;
}
void FatigueFSM_SetScore(FatigueFSM* fsm, float score)
{
    if (!fsm) return;
    fsm->fatigue_score = fsm->load.work_load = nonnegative(score);
    fsm->load.reminder_active = fsm->load.work_load >= EG_REMINDER_TRIGGER_LOAD;
    fsm->load.reminder_fired = false;
}
float FatigueFSM_GetScore(const FatigueFSM* fsm) { return fsm ? fsm->load.work_load : 0.0f; }
const WorkLoad* FatigueFSM_GetLoad(const FatigueFSM* fsm) { return fsm ? &fsm->load : NULL; }
PresenceState FatigueFSM_GetPresence(const FatigueFSM* fsm) { return fsm ? fsm->presence : PRESENCE_ABSENT; }
void FatigueFSM_InvalidateObservation(FatigueFSM* fsm)
{
    if (!fsm) return;
    fsm->presence = fsm->interval_presence = PRESENCE_ABSENT;
    fsm->last_evidence = PRESENCE_EVIDENCE_ABSENT;
    fsm->present_sample_count = fsm->away_sample_count = 0;
    fsm->candidate_elapsed_sec = fsm->away_elapsed_sec = fsm->interval_sec = 0.0f;
    fsm->settled = false;
    fsm->has_observation = false;
    fsm->last_state = FSM_AWAY_RESTING;
    fsm->load.reminder_fired = false;
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));
}
bool FatigueFSM_Update(FatigueFSM* fsm, PresenceEvidence evidence,
                       const PostureFlags* posture, float dt, FsmState* out_state)
{
    if (!fsm || !out_state || !isfinite(dt) || dt < 0.0f ||
        evidence < PRESENCE_EVIDENCE_PRESENT || evidence > PRESENCE_EVIDENCE_ABSENT) return false;
    const bool continuous = fsm->has_observation && dt > 0.0f && dt <= EG_OBSERVATION_MAX_GAP_SEC;
    const bool same = continuous && evidence == fsm->last_evidence;
    fsm->interval_presence = PRESENCE_ABSENT;
    fsm->interval_sec = 0.0f;
    fsm->settled = false;
    fsm->load.reminder_fired = false;
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));
    // 区间两端必须是同类可靠观测；首帧、边界和长缺口不生成工作或休息。
    if (!same) {
        fsm->present_sample_count = fsm->away_sample_count = 0;
        fsm->candidate_elapsed_sec = 0.0f;
        fsm->away_elapsed_sec = 0.0f;
    } else {
        fsm->candidate_elapsed_sec = fminf(EG_PRESENCE_CONFIRM_SEC,
                                          fsm->candidate_elapsed_sec + dt);
    }
    if (evidence == PRESENCE_EVIDENCE_PRESENT) {
        if (fsm->present_sample_count < EG_RETURN_CONFIRM_SAMPLES) ++fsm->present_sample_count;
        if (same && fsm->present_sample_count >= EG_RETURN_CONFIRM_SAMPLES &&
            fsm->candidate_elapsed_sec >= EG_PRESENCE_CONFIRM_SEC) {
            fsm->presence = fsm->interval_presence = PRESENCE_PRESENT;
            fsm->interval_sec = dt;
            fsm->settled = true;
        }
    } else {
        if (fsm->away_sample_count < EG_AWAY_CONFIRM_SAMPLES) ++fsm->away_sample_count;
        if (same && fsm->away_sample_count >= EG_AWAY_CONFIRM_SAMPLES &&
            fsm->candidate_elapsed_sec >= EG_PRESENCE_CONFIRM_SEC) {
            fsm->presence = fsm->interval_presence = PRESENCE_ABSENT;
            fsm->interval_sec = dt;
            fsm->settled = true;
        }
    }
    fsm->has_observation = true;
    fsm->last_evidence = evidence;
    // 未结算帧沿用已确认的 presence 作为展示状态，不输出 UNKNOWN，也不累加负荷。
    if (!fsm->settled) {
        fsm->last_state = fsm->presence == PRESENCE_PRESENT
                              ? FSM_NORMAL_WORK : FSM_AWAY_RESTING;
    } else if (fsm->interval_presence == PRESENCE_PRESENT) {
        fsm->load.work_load += (100.0 / fsm->work_duration_sec) * dt;
        fsm->away_elapsed_sec = 0.0f;
        fsm->last_state = FSM_NORMAL_WORK;
        if (posture) {
            fsm->last_flags = *posture;
            if (Posture_IsPoor(posture)) {
                fsm->last_state = FSM_SLOUCHING;
                fsm->load.posture_load += (50.0 / fsm->work_duration_sec) * dt;
            } else {
                fsm->load.posture_load = nonnegative(fsm->load.posture_load -
                                                    (50.0 / fsm->work_duration_sec) * dt);
                if (posture->static_posture) fsm->last_state = FSM_LOW_ACTIVITY;
            }
        }
    } else {
        fsm->away_elapsed_sec += dt;
        fsm->load.work_load = nonnegative(fsm->load.work_load - (100.0 / fsm->rest_duration_sec) * dt);
        fsm->load.posture_load = nonnegative(fsm->load.posture_load - (100.0 / fsm->rest_duration_sec) * dt);
        if (fsm->away_elapsed_sec >= fsm->rest_duration_sec)
            fsm->load.work_load = fsm->load.posture_load = 0.0f;
        fsm->last_state = FSM_AWAY_RESTING;
    }
    if (!fsm->load.reminder_active && fsm->load.work_load + 1e-8 >= EG_REMINDER_TRIGGER_LOAD) {
        fsm->load.reminder_active = fsm->load.reminder_fired = true;
    } else if (fsm->load.reminder_active && fsm->load.work_load <= EG_REMINDER_RELEASE_LOAD) {
        fsm->load.reminder_active = false;
    }
    fsm->fatigue_score = fsm->load.work_load;
    *out_state = fsm->last_state;
    return true;
}
