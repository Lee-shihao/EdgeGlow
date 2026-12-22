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

#define PRESENCE_CONF     0.35f
#define STRETCH_CONF      0.50f
#define DEFAULT_BASE_W    0.20f
#define DEFAULT_BASE_D    0.12f
#define LEAN_RATIO        1.15f
#define HEAD_DOWN_RATIO   0.78f
#define STIFFNESS_SIGMA   0.008f
#define BASE_RATE_TOTAL   100.0f
#define STRETCH_BONUS     15.0f
#define AWAY_SAMPLES      2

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
    fsm->work_duration_sec = work_duration_sec > 1.0f ? work_duration_sec : 2700.0f;
    fsm->rest_duration_sec = rest_duration_sec > 1.0f ? rest_duration_sec : 180.0f;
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
    fsm->away_elapsed_sec = 0.0f;
    fsm->ring_head = 0;
    fsm->ring_count = 0;
    fsm->last_state = FSM_NORMAL_WORK;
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

static bool RingIsStiff(const FatigueFSM* fsm)
{
    double sum_x = 0.0;
    double sum_y = 0.0;
    double sum_xx = 0.0;
    double sum_yy = 0.0;
    double mean_x, mean_y;
    double var_x, var_y;
    int i;

    if (fsm->ring_count != EG_STIFFNESS_WINDOW) {
        return false;
    }

    for (i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        double x = (double)fsm->ring_x[i];
        double y = (double)fsm->ring_y[i];
        sum_x += x;
        sum_y += y;
        sum_xx += x * x;
        sum_yy += y * y;
    }

    mean_x = sum_x / (double)EG_STIFFNESS_WINDOW;
    mean_y = sum_y / (double)EG_STIFFNESS_WINDOW;
    var_x = sum_xx / (double)EG_STIFFNESS_WINDOW - mean_x * mean_x;
    var_y = sum_yy / (double)EG_STIFFNESS_WINDOW - mean_y * mean_y;
    if (var_x < 0.0) {
        var_x = 0.0;
    }
    if (var_y < 0.0) {
        var_y = 0.0;
    }
    return sqrt(var_x + var_y) < (double)STIFFNESS_SIGMA;
}

static void RingPush(FatigueFSM* fsm, float x, float y)
{
    fsm->ring_x[fsm->ring_head] = x;
    fsm->ring_y[fsm->ring_head] = y;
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

bool FatigueFSM_Update(FatigueFSM* fsm, const PoseDescriptor* pose, float dt, FsmState* out_state)
{
    float score;
    float rate;
    FsmState state;
    bool lean;
    bool head_down;
    bool stiff;

    if (fsm == NULL || pose == NULL || out_state == NULL || dt <= 0.0f) {
        return false;
    }

    score = fsm->fatigue_score;
    rate = BASE_RATE_TOTAL / fsm->work_duration_sec;

    if (!pose->present) {
        ++fsm->away_sample_count;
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
        fsm->away_elapsed_sec = 0.0f;
        RingPush(fsm, pose->center_x, pose->center_y);

        lean = pose->shoulder_width > LEAN_RATIO * base_width(fsm);
        head_down = pose->neck_dy < HEAD_DOWN_RATIO * base_depth(fsm);
        stiff = RingIsStiff(fsm);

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

void FatigueFSM_TickLowLight(FatigueFSM* fsm, float dt, FsmState* out_state)
{
    if (fsm == NULL || out_state == NULL || dt <= 0.0f) {
        return;
    }
    fsm->fatigue_score = clamp_nonnegative(
        fsm->fatigue_score + (BASE_RATE_TOTAL / fsm->work_duration_sec) * dt);
    fsm->away_sample_count = 0;
    fsm->away_elapsed_sec = 0.0f;
    RingClear(fsm);
    fsm->last_state = FSM_NORMAL_WORK;
    *out_state = FSM_NORMAL_WORK;
}
