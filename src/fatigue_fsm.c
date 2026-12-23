#include "fatigue_fsm.h"

#include <math.h>
#include <stddef.h>
#include <string.h>

#define BASE_RATE_TOTAL        100.0f
#define POSTURE_RATE_TOTAL      50.0f  // 姿态附加负荷在持续异常姿态下的满速增长（约 100 分钟满 100）
#define POSTURE_DECAY_FACTOR    0.5f   // 姿态正常时姿态附加负荷的相对衰减速度

static float clamp_nonnegative(float value)
{
    return value > 0.0f ? value : 0.0f;
}

void FatigueFSM_Init(FatigueFSM* fsm, float work_duration_sec, float rest_duration_sec)
{
    if (fsm == NULL) {
        return;
    }
    memset(fsm, 0, sizeof(*fsm));
    fsm->work_duration_sec = work_duration_sec > 1.0f
                                 ? work_duration_sec
                                 : (float)EG_WORK_DURATION_SEC;
    fsm->rest_duration_sec = rest_duration_sec > 1.0f
                                 ? rest_duration_sec
                                 : (float)EG_REST_DURATION_SEC;
    fsm->presence = PRESENCE_UNKNOWN;
    fsm->last_state = FSM_NORMAL_WORK;
}

void FatigueFSM_Reset(FatigueFSM* fsm)
{
    if (fsm == NULL) {
        return;
    }
    const float work_duration = fsm->work_duration_sec;
    const float rest_duration = fsm->rest_duration_sec;
    memset(&fsm->load, 0, sizeof(fsm->load));
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));
    fsm->fatigue_score = 0.0f;
    fsm->work_duration_sec = work_duration;
    fsm->rest_duration_sec = rest_duration;
    fsm->away_sample_count = 0;
    fsm->present_sample_count = 0;
    fsm->away_elapsed_sec = 0.0f;
    fsm->presence = PRESENCE_UNKNOWN;
    fsm->last_state = FSM_NORMAL_WORK;
    fsm->recovering = false;
}

void FatigueFSM_SetScore(FatigueFSM* fsm, float score)
{
    if (fsm == NULL) {
        return;
    }
    const float value = clamp_nonnegative(score);
    fsm->fatigue_score = value;
    fsm->load.work_load = value;
    fsm->load.reminder_active = value >= EG_REMINDER_TRIGGER_LOAD;
    fsm->load.reminder_fired = false;
}

float FatigueFSM_GetScore(const FatigueFSM* fsm)
{
    return fsm == NULL ? 0.0f : fsm->fatigue_score;
}

const WorkLoad* FatigueFSM_GetLoad(const FatigueFSM* fsm)
{
    return fsm == NULL ? NULL : &fsm->load;
}

PresenceResult FatigueFSM_ClassifySample(const PoseDescriptor* pose, float avg_luma)
{
    // 保持旧接口可用。在位判定由 PresenceDetector 基于原始关键点完成；
    // 只有低亮度或缺少描述符时保守输出 UNKNOWN，否则委托给姿态可用性门控。
    PresenceResult result = {PRESENCE_UNKNOWN, 0.0f, false};
    if (avg_luma < EG_PRESENCE_BLIND_LUMA ||
        avg_luma > EG_PRESENCE_OVEREXPOSED_LUMA) {
        return result;
    }
    result.image_usable = true;
    if (pose == NULL) {
        return result;
    }
    if (Posture_IsUsable(pose)) {
        result.state = PRESENCE_PRESENT;
        result.confidence = pose->avg_confidence;
        return result;
    }
    if (pose->avg_confidence < EG_ABSENT_CONF) {
        result.state = PRESENCE_ABSENT;
    }
    result.confidence = pose->avg_confidence;
    return result;
}

static void update_posture_load(WorkLoad* load, PresenceState presence,
                                const PostureFlags* posture, float dt,
                                float work_duration_sec, float rest_duration_sec)
{
    float next = load->posture_load;

    if (presence == PRESENCE_UNKNOWN) {
        return;  // 不确定：冻结
    }
    if (presence == PRESENCE_ABSENT || posture == NULL) {
        // 离席：姿态附加负荷随恢复逐渐下降；PRESENT 但姿态不可用同样不清零。
        next = clamp_nonnegative(next - (BASE_RATE_TOTAL / rest_duration_sec) * dt);
    } else if (Posture_IsAnyFlag(posture)) {
        next = clamp_nonnegative(next + (POSTURE_RATE_TOTAL / work_duration_sec) * dt);
    } else {
        next = clamp_nonnegative(next - (BASE_RATE_TOTAL / work_duration_sec) *
                                           POSTURE_DECAY_FACTOR * dt);
    }
    load->posture_load = next;
}

/* 阶段 1：状态转移与连续确认计数。不修改工作负荷。返回更新后的状态。 */
static FsmState advance_state(FatigueFSM* fsm, PresenceState presence)
{
    const FsmState prev = fsm->last_state;
    FsmState next = prev;

    if (presence == PRESENCE_PRESENT) {
        fsm->away_sample_count = 0;
        if (fsm->present_sample_count < EG_RETURN_CONFIRM_SAMPLES) {
            ++fsm->present_sample_count;
        }
        if (fsm->present_sample_count >= EG_RETURN_CONFIRM_SAMPLES) {
            // 连续确认返回：清空离席恢复进度。
            fsm->away_elapsed_sec = 0.0f;
            fsm->recovering = false;
            next = FSM_NORMAL_WORK;
        } else if (prev == FSM_AWAY_RESTING) {
            // 恢复中单帧 PRESENT 抖动：暂停恢复、保留进度、离开恢复角标。
            next = FSM_SLOUCHING;
        }
    } else if (presence == PRESENCE_ABSENT) {
        fsm->present_sample_count = 0;
        if (fsm->away_sample_count < EG_AWAY_CONFIRM_SAMPLES) {
            ++fsm->away_sample_count;
        }
        if (fsm->away_sample_count >= EG_AWAY_CONFIRM_SAMPLES) {
            next = FSM_AWAY_RESTING;
        }
    } else {
        // PRESENCE_UNKNOWN：中断连续确认：ABSENT-UNKNOWN-ABSENT 不等于连续两次 ABSENT。
        // 恢复期间出现 UNKNOWN 不永久停留恢复态，也不清零恢复进度。
        fsm->away_sample_count = 0;
        fsm->present_sample_count = 0;
        if (prev == FSM_AWAY_RESTING) {
            next = FSM_SLOUCHING;
        }
    }

    fsm->last_state = next;
    return next;
}

bool FatigueFSM_Update(FatigueFSM* fsm, PresenceState presence,
                       const PostureFlags* posture, float dt, FsmState* out_state)
{
    if (fsm == NULL || out_state == NULL || !(dt > 0.0f)) {
        return false;
    }

    // ---- 1. 状态转移与确认计数（不触碰工作负荷）----
    (void)advance_state(fsm, presence);

    // ---- 2. 基础工作负荷：只由在位状态驱动，与姿态可用性无关 ----
    bool worked = false;
    if (presence == PRESENCE_PRESENT) {
        // 恢复中或恢复刚被中断后的单帧 PRESENT：等待连续确认返回，不计入工作。
        if (!fsm->recovering ||
            fsm->present_sample_count >= EG_RETURN_CONFIRM_SAMPLES) {
            const float rate = BASE_RATE_TOTAL / fsm->work_duration_sec;
            fsm->load.work_load = clamp_nonnegative(fsm->load.work_load + rate * dt);
            worked = true;
        }
    } else if (presence == PRESENCE_ABSENT && fsm->last_state == FSM_AWAY_RESTING) {
        // 确认离席并处于恢复态：每帧按恢复速率下降（含刚进入恢复的这一帧）。
        // 单帧 PRESENT 抖动后再次确认 ABSENT 时，沿用已累计的恢复进度。
        fsm->recovering = true;
        {
            const float rate = BASE_RATE_TOTAL / fsm->rest_duration_sec;
            fsm->away_elapsed_sec += dt;
            fsm->load.work_load = clamp_nonnegative(fsm->load.work_load - rate * dt);
            if (fsm->load.work_load <= 0.0f) {
                fsm->load.work_load = 0.0f;
                // 负荷恢复到 0：恢复进度在确认返回或超时前仍保留，
                // 以便离席中的单帧抖动不会丢失“已恢复满”这一事实。
                fsm->recovering = false;
            }
        }
    }
    // UNKNOWN：冻结，不增长、不恢复、不切换可观察状态。

    fsm->load.reminder_fired = false;
    fsm->presence = presence;
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));

    if (worked) {
        if (posture != NULL && Posture_IsAnyFlag(posture)) {
            fsm->last_flags = *posture;
            fsm->last_state = FSM_SLOUCHING;
        } else {
            fsm->last_state = FSM_NORMAL_WORK;
        }
    }

    update_posture_load(&fsm->load, presence, posture, dt,
                        fsm->work_duration_sec, fsm->rest_duration_sec);

    // ---- 3. 提醒迟滞：达到触发阈值后保持激活，直到负荷降到解除阈值以下 ----
    // UNKNOWN 不改变负荷，因此既不会触发新提醒也不会自动解除。
    if (!fsm->load.reminder_active && fsm->load.work_load >= EG_REMINDER_TRIGGER_LOAD) {
        fsm->load.reminder_active = true;
        fsm->load.reminder_fired = true;
    } else if (fsm->load.reminder_active && fsm->load.work_load <= EG_REMINDER_RELEASE_LOAD) {
        fsm->load.reminder_active = false;
    }

    fsm->fatigue_score = fsm->load.work_load;
    *out_state = fsm->last_state;
    return true;
}
