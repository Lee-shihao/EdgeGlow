#include "posture.h"

#include <math.h>
#include <string.h>

#define DEFAULT_BASE_W      0.20f
#define DEFAULT_BASE_D      0.12f
#define LEAN_RATIO          1.15f
#define HEAD_DOWN_RATIO     0.78f
#define STATIC_CENTER       0.008f
#define STATIC_NOSE         0.012f
#define STATIC_SHOULDER     0.010f

static float base_width(const PostureAnalyzer* analyzer)
{
    return analyzer->has_baseline ? analyzer->base_shoulder_width : DEFAULT_BASE_W;
}

static float base_depth(const PostureAnalyzer* analyzer)
{
    return analyzer->has_baseline ? analyzer->base_neck_dy : DEFAULT_BASE_D;
}

void Posture_ComputeDescriptor(const float kp[EG_KEYPOINT_COUNT][3], PoseDescriptor* out)
{
    if (kp == NULL || out == NULL) {
        return;
    }

    const float nose_y = kp[EG_KP_NOSE][0];
    const float lx = kp[EG_KP_LEFT_SHOULDER][1];
    const float ly = kp[EG_KP_LEFT_SHOULDER][0];
    const float rx = kp[EG_KP_RIGHT_SHOULDER][1];
    const float ry = kp[EG_KP_RIGHT_SHOULDER][0];

    const float shoulder_dx = lx - rx;
    const float shoulder_dy = ly - ry;
    out->shoulder_width = sqrtf(shoulder_dx * shoulder_dx + shoulder_dy * shoulder_dy);
    out->neck_dy = (ly + ry) * 0.5f - nose_y;
    out->center_x = (lx + rx) * 0.5f;
    out->center_y = (ly + ry) * 0.5f;
    out->nose_x = kp[EG_KP_NOSE][1];
    out->nose_y = nose_y;

    const float confidence_sum =
        kp[EG_KP_NOSE][2] + kp[EG_KP_LEFT_EAR][2] + kp[EG_KP_RIGHT_EAR][2] +
        kp[EG_KP_LEFT_SHOULDER][2] + kp[EG_KP_RIGHT_SHOULDER][2] +
        kp[EG_KP_LEFT_WRIST][2] + kp[EG_KP_RIGHT_WRIST][2];
    out->avg_confidence = confidence_sum / 7.0f;
}

bool Posture_IsUsable(const PoseDescriptor* pose)
{
    if (pose == NULL) {
        return false;
    }
    /* 只使用上半身 7 点置信度：与几何特征同源，不受被遮挡的下半身拖累。 */
    if (pose->avg_confidence < EG_POSE_USABLE_CONF) {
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

void Posture_Init(PostureAnalyzer* analyzer)
{
    if (analyzer == NULL) {
        return;
    }
    memset(analyzer, 0, sizeof(*analyzer));
    analyzer->base_shoulder_width = DEFAULT_BASE_W;
    analyzer->base_neck_dy = DEFAULT_BASE_D;
}

void Posture_ClearTransient(PostureAnalyzer* analyzer)
{
    if (analyzer == NULL) {
        return;
    }
    analyzer->ring_head = 0;
    analyzer->ring_count = 0;
    memset(&analyzer->last_flags, 0, sizeof(analyzer->last_flags));
}
void Posture_Reset(PostureAnalyzer* analyzer)
{
    Posture_ClearTransient(analyzer);
}

void Posture_SetBaseline(PostureAnalyzer* analyzer, float shoulder_width, float neck_dy)
{
    if (analyzer == NULL || shoulder_width <= 0.0f || neck_dy <= 0.0f) {
        return;
    }
    analyzer->has_baseline = true;
    analyzer->base_shoulder_width = shoulder_width;
    analyzer->base_neck_dy = neck_dy;
}

static double ring_stddev(const float* values)
{
    double sum = 0.0;
    double sum_sq = 0.0;
    for (int i = 0; i < EG_STATIC_WINDOW; ++i) {
        const double v = (double)values[i];
        sum += v;
        sum_sq += v * v;
    }
    const double mean = sum / (double)EG_STATIC_WINDOW;
    double variance = sum_sq / (double)EG_STATIC_WINDOW - mean * mean;
    if (variance < 0.0) {
        variance = 0.0;
    }
    return sqrt(variance);
}

static bool ring_is_static(const PostureAnalyzer* analyzer)
{
    if (analyzer->ring_count != EG_STATIC_WINDOW) {
        return false;
    }
    const double center_sigma = sqrt(
        ring_stddev(analyzer->ring_x) * ring_stddev(analyzer->ring_x) +
        ring_stddev(analyzer->ring_y) * ring_stddev(analyzer->ring_y));
    const double nose_sigma = sqrt(
        ring_stddev(analyzer->ring_nose_x) * ring_stddev(analyzer->ring_nose_x) +
        ring_stddev(analyzer->ring_nose_y) * ring_stddev(analyzer->ring_nose_y));
    const double shoulder_sigma = ring_stddev(analyzer->ring_shoulder_w);

    return center_sigma < (double)STATIC_CENTER &&
           nose_sigma < (double)STATIC_NOSE &&
           shoulder_sigma < (double)STATIC_SHOULDER;
}

static void ring_push(PostureAnalyzer* analyzer, const PoseDescriptor* pose)
{
    const int index = analyzer->ring_head;
    analyzer->ring_x[index] = pose->center_x;
    analyzer->ring_y[index] = pose->center_y;
    analyzer->ring_nose_x[index] = pose->nose_x;
    analyzer->ring_nose_y[index] = pose->nose_y;
    analyzer->ring_shoulder_w[index] = pose->shoulder_width;
    analyzer->ring_head = (analyzer->ring_head + 1) % EG_STATIC_WINDOW;
    if (analyzer->ring_count < EG_STATIC_WINDOW) {
        ++analyzer->ring_count;
    }
}

void Posture_Analyze(PostureAnalyzer* analyzer, const PoseDescriptor* pose,
                     PostureFlags* out_flags)
{
    if (analyzer == NULL || pose == NULL || out_flags == NULL) {
        return;
    }

    ring_push(analyzer, pose);

    const float base_w = base_width(analyzer);
    const float base_d = base_depth(analyzer);
    const bool leaning = pose->shoulder_width > LEAN_RATIO * base_w;

    /* 同时使用绝对颈距与相对肩宽比例，降低摄像头距离/角度变化的影响。
       该指标是图像空间的低头指标，不是颈椎角度。 */
    bool head_down = pose->neck_dy < HEAD_DOWN_RATIO * base_d;
    if (!head_down && base_w > 1.0e-4f && pose->shoulder_width > 1.0e-4f) {
        const float base_ratio = base_d / base_w;
        const float ratio = pose->neck_dy / pose->shoulder_width;
        if (ratio < HEAD_DOWN_RATIO * base_ratio) {
            head_down = true;
        }
    }

    PostureFlags flags = {leaning, head_down, ring_is_static(analyzer)};
    analyzer->last_flags = flags;
    *out_flags = flags;
}
