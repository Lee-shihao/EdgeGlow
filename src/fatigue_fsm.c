#include "fatigue_fsm.h"

#include <math.h>
#include <string.h>

/* COCO 关键点索引：仅取与桌面办公姿态强相关的 7 个上半身关键点。 */
enum {
    KP_NOSE = 0,
    KP_LEFT_EAR = 3,
    KP_RIGHT_EAR = 4,
    KP_LEFT_SHOULDER = 5,
    KP_RIGHT_SHOULDER = 6,
    KP_LEFT_WRIST = 9,
    KP_RIGHT_WRIST = 10
};

#define PRESENCE_CONF      0.35f
#define USABLE_CONF        0.35f
#define ABSENT_CONF        USABLE_CONF  // 无有效人体且置信度低于可用门槛，判定无人候选
#define BLIND_LUMA         10.0f   // 近全黑时视觉不可信，禁止判离开
#define STRETCH_CONF       0.50f
#define DEFAULT_BASE_W     0.20f
#define DEFAULT_BASE_D     0.12f
#define LEAN_RATIO         1.15f
#define HEAD_DOWN_RATIO    0.78f
#define STIFFNESS_CENTER   0.008f
#define STIFFNESS_NOSE     0.012f
#define STIFFNESS_SHOULDER 0.010f
#define BASE_RATE_TOTAL    100.0f
#define STRETCH_BONUS      15.0f
#define AWAY_SAMPLES       2
#define AWAY_CANCEL_SAMPLES 2   // 连续两帧有效在位才放弃离席恢复进度

static float clamp_nonnegative(float value)
{
    return value > 0.0f ? value : 0.0f;
}

static float base_width(const FatigueFSM* fsm)
{
    return fsm->has_baseline ? fsm->base_shoulder_width : DEFAULT_BASE_W;
}

static float base_depth(const FatigueFSM* fsm)
{
    return fsm->has_baseline ? fsm->base_neck_dy : DEFAULT_BASE_D;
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
    fsm->base_shoulder_width = DEFAULT_BASE_W;
    fsm->base_neck_dy = DEFAULT_BASE_D;
    fsm->last_state = FSM_NORMAL_WORK;
}

void FatigueFSM_Reset(FatigueFSM* fsm)
{
    if (fsm == NULL) {
        return;
    }
    fsm->fatigue_score = 0.0f;
    fsm->away_sample_count = 0;
    fsm->present_sample_count = 0;
    fsm->away_elapsed_sec = 0.0f;
    fsm->ring_head = 0;
    fsm->ring_count = 0;
    fsm->last_state = FSM_NORMAL_WORK;
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));
}

void FatigueFSM_SetScore(FatigueFSM* fsm, float score)
{
    if (fsm == NULL) {
        return;
    }
    fsm->fatigue_score = score > 0.0f ? score : 0.0f;
}

void FatigueFSM_SetBaseline(FatigueFSM* fsm, float shoulder_width, float neck_dy)
{
    if (fsm == NULL || shoulder_width <= 0.0f || neck_dy <= 0.0f) {
        return;
    }
    fsm->has_baseline = true;
    fsm->base_shoulder_width = shoulder_width;
    fsm->base_neck_dy = neck_dy;
}

float FatigueFSM_GetScore(const FatigueFSM* fsm)
{
    return fsm == NULL ? 0.0f : fsm->fatigue_score;
}

void FatigueFSM_ComputePose(const float kp[EG_KEYPOINT_COUNT][3], PoseDescriptor* out)
{
    float nose_y, nose_score;
    float left_ear_score, right_ear_score;
    float lx, ly, rx, ry;
    float lw_y, lw_score, rw_y, rw_score;
    float confidence_sum;
    float shoulder_dx, shoulder_dy;

    if (kp == NULL || out == NULL) {
        return;
    }

    nose_y = kp[KP_NOSE][0];
    nose_score = kp[KP_NOSE][2];
    left_ear_score = kp[KP_LEFT_EAR][2];
    right_ear_score = kp[KP_RIGHT_EAR][2];

    lx = kp[KP_LEFT_SHOULDER][1];
    ly = kp[KP_LEFT_SHOULDER][0];
    rx = kp[KP_RIGHT_SHOULDER][1];
    ry = kp[KP_RIGHT_SHOULDER][0];

    lw_y = kp[KP_LEFT_WRIST][0];
    lw_score = kp[KP_LEFT_WRIST][2];
    rw_y = kp[KP_RIGHT_WRIST][0];
    rw_score = kp[KP_RIGHT_WRIST][2];

    shoulder_dx = lx - rx;
    shoulder_dy = ly - ry;
    out->shoulder_width = sqrtf(shoulder_dx * shoulder_dx + shoulder_dy * shoulder_dy);
    out->neck_dy = (ly + ry) * 0.5f - nose_y;
    out->center_x = (lx + rx) * 0.5f;
    out->center_y = (ly + ry) * 0.5f;
    out->nose_x = kp[KP_NOSE][1];
    out->nose_y = nose_y;

    confidence_sum = 0.0f;
    confidence_sum += kp[KP_NOSE][2];
    confidence_sum += kp[KP_LEFT_EAR][2];
    confidence_sum += kp[KP_RIGHT_EAR][2];
    confidence_sum += kp[KP_LEFT_SHOULDER][2];
    confidence_sum += kp[KP_RIGHT_SHOULDER][2];
    confidence_sum += kp[KP_LEFT_WRIST][2];
    confidence_sum += kp[KP_RIGHT_WRIST][2];
    out->avg_confidence = confidence_sum / 7.0f;

    out->present = (kp[KP_LEFT_SHOULDER][2] > PRESENCE_CONF &&
                    kp[KP_RIGHT_SHOULDER][2] > PRESENCE_CONF &&
                    (nose_score > PRESENCE_CONF ||
                     left_ear_score > PRESENCE_CONF ||
                     right_ear_score > PRESENCE_CONF));

    out->stretching = (lw_score > STRETCH_CONF && rw_score > STRETCH_CONF &&
                       lw_y < nose_y && rw_y < nose_y);
}

static double RingStdDev(const float* values)
{
    double sum = 0.0;
    double sum_sq = 0.0;
    int i;

    for (i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        const double v = (double)values[i];
        sum += v;
        sum_sq += v * v;
    }
    const double mean = sum / (double)EG_STIFFNESS_WINDOW;
    double variance = sum_sq / (double)EG_STIFFNESS_WINDOW - mean * mean;
    if (variance < 0.0) {
        variance = 0.0;
    }
    return sqrt(variance);
}

static bool RingIsStiff(const FatigueFSM* fsm)
{
    if (fsm->ring_count != EG_STIFFNESS_WINDOW) {
        return false;
    }
    const double center_sigma = sqrt(
        RingStdDev(fsm->ring_x) * RingStdDev(fsm->ring_x) +
        RingStdDev(fsm->ring_y) * RingStdDev(fsm->ring_y));
    const double nose_sigma = sqrt(
        RingStdDev(fsm->ring_nose_x) * RingStdDev(fsm->ring_nose_x) +
        RingStdDev(fsm->ring_nose_y) * RingStdDev(fsm->ring_nose_y));
    const double shoulder_sigma = RingStdDev(fsm->ring_shoulder_w);

    return center_sigma < (double)STIFFNESS_CENTER &&
           nose_sigma < (double)STIFFNESS_NOSE &&
           shoulder_sigma < (double)STIFFNESS_SHOULDER;
}

static void RingPush(FatigueFSM* fsm, const PoseDescriptor* pose)
{
    const int index = fsm->ring_head;
    fsm->ring_x[index] = pose->center_x;
    fsm->ring_y[index] = pose->center_y;
    fsm->ring_nose_x[index] = pose->nose_x;
    fsm->ring_nose_y[index] = pose->nose_y;
    fsm->ring_shoulder_w[index] = pose->shoulder_width;
    fsm->ring_head = (fsm->ring_head + 1) % EG_STIFFNESS_WINDOW;
    if (fsm->ring_count < EG_STIFFNESS_WINDOW) {
        ++fsm->ring_count;
    }
}

static void RingClear(FatigueFSM* fsm)
{
    fsm->ring_head = 0;
    fsm->ring_count = 0;
}

bool FatigueFSM_IsPoseUsable(const PoseDescriptor* pose)
{
    if (pose == NULL || !pose->present) {
        return false;
    }

    /* 只使用上半身 7 点置信度：与几何特征同源，不受被遮挡的下半身拖累。 */
    if (pose->avg_confidence < USABLE_CONF) {
        return false;
    }
    if (pose->shoulder_width < 0.06f || pose->shoulder_width > 0.95f) {
        return false;
    }
    if (pose->neck_dy < -0.60f || pose->neck_dy > 0.90f) {
        return false;
    }
    if (pose->center_x < -0.05f || pose->center_x > 1.05f ||
        pose->center_y < -0.05f || pose->center_y > 1.05f) {
        return false;
    }
    return true;
}

SampleVerdict FatigueFSM_ClassifySample(const PoseDescriptor* pose, float avg_luma)
{
    if (pose == NULL) {
        return SAMPLE_UNCERTAIN;
    }

    /* 确认无人：非近全黑、无可靠人体且上半身置信度低于可用门槛。
       近全黑时视觉不可信，不判离开。 */
    if (avg_luma >= BLIND_LUMA && !pose->present &&
        pose->avg_confidence < ABSENT_CONF) {
        return SAMPLE_ABSENT;
    }

    if (FatigueFSM_IsPoseUsable(pose)) {
        return SAMPLE_OK;
    }

    /* 暗光、低置信、几何不可信：不改变疲劳度，也不改变可观察状态。 */
    return SAMPLE_UNCERTAIN;
}

bool FatigueFSM_Update(FatigueFSM* fsm, const PoseDescriptor* pose, float dt, FsmState* out_state)
{
    float score;
    float rate;
    FsmState state;
    bool lean = false;
    bool head_down = false;
    bool stiff = false;

    if (fsm == NULL || pose == NULL || out_state == NULL || dt <= 0.0f) {
        return false;
    }

    score = fsm->fatigue_score;
    rate = BASE_RATE_TOTAL / fsm->work_duration_sec;
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));

    if (!pose->present) {
        ++fsm->away_sample_count;
        fsm->present_sample_count = 0;
        if (fsm->away_sample_count >= AWAY_SAMPLES) {
            state = FSM_AWAY_RESTING;
            fsm->away_elapsed_sec += dt;
            score -= (BASE_RATE_TOTAL / fsm->rest_duration_sec) * dt;
            if (fsm->away_elapsed_sec >= fsm->rest_duration_sec || score <= 0.0f) {
                score = 0.0f;
                fsm->away_elapsed_sec = 0.0f;
            }
            RingClear(fsm);
        } else {
            state = fsm->last_state;
        }
    } else {
        fsm->away_sample_count = 0;
        // 单帧识别抖动不清空已累计的离席恢复时长；连续在位才视为真正回来。
        if (fsm->present_sample_count < AWAY_CANCEL_SAMPLES) {
            ++fsm->present_sample_count;
        }
        if (fsm->present_sample_count >= AWAY_CANCEL_SAMPLES) {
            fsm->away_elapsed_sec = 0.0f;
        }
        RingPush(fsm, pose);

        const float base_w = base_width(fsm);
        const float base_d = base_depth(fsm);
        lean = pose->shoulder_width > LEAN_RATIO * base_w;

        /* 同时使用绝对颈距与相对肩宽比例，降低摄像头距离/角度变化的影响 */
        head_down = pose->neck_dy < HEAD_DOWN_RATIO * base_d;
        if (!head_down && base_w > 1.0e-4f && pose->shoulder_width > 1.0e-4f) {
            const float base_ratio = base_d / base_w;
            const float ratio = pose->neck_dy / pose->shoulder_width;
            if (ratio < HEAD_DOWN_RATIO * base_ratio) {
                head_down = true;
            }
        }
        stiff = RingIsStiff(fsm);

        fsm->last_flags.leaning = lean;
        fsm->last_flags.head_down = head_down;
        fsm->last_flags.stiff = stiff;

        if (pose->stretching) {
            score = clamp_nonnegative(score - STRETCH_BONUS);
            state = FSM_NORMAL_WORK;
        } else if (lean || head_down || stiff) {
            score += rate * 1.5f * dt;
            state = FSM_SLOUCHING;
        } else {
            score += rate * dt;
            state = FSM_NORMAL_WORK;
        }
    }

    fsm->fatigue_score = clamp_nonnegative(score);
    fsm->last_state = state;
    *out_state = state;
    return true;
}

void FatigueFSM_TickUnknown(FatigueFSM* fsm, float dt, FsmState* out_state)
{
    if (fsm == NULL || out_state == NULL || dt <= 0.0f) {
        return;
    }
    RingClear(fsm);
    memset(&fsm->last_flags, 0, sizeof(fsm->last_flags));
    *out_state = fsm->last_state;
}
