#include "presence.h"

#include <math.h>
#include <stddef.h>

static float clamp01(float value)
{
    if (value < 0.0f) {
        return 0.0f;
    }
    if (value > 1.0f) {
        return 1.0f;
    }
    return value;
}

static float dist2d(float y0, float x0, float y1, float x1)
{
    const float dy = y1 - y0;
    const float dx = x1 - x0;
    return sqrtf(dy * dy + dx * dx);
}

static bool in_frame(const float kp[EG_KEYPOINT_COUNT][3], int index)
{
    return isfinite(kp[index][2]) && kp[index][2] >= 0.0f && kp[index][2] <= 1.0f &&
           kp[index][1] >= 0.0f && kp[index][1] <= 1.0f &&
           kp[index][0] >= 0.0f && kp[index][0] <= 1.0f;
}

bool Presence_KeypointValid(const float kp[EG_KEYPOINT_COUNT][3], int index, float min_score)
{
    return kp != NULL && index >= 0 && index < EG_KEYPOINT_COUNT &&
           in_frame(kp, index) && kp[index][2] >= min_score;
}

bool Presence_ImageUsable(float avg_luma)
{
    return isfinite(avg_luma) && avg_luma >= EG_PRESENCE_MIN_SAMPLE_LUMA &&
           avg_luma < EG_PRESENCE_MAX_SAMPLE_LUMA;
}

// 关键点可见置信度：画面外的点视作无证据（0）。
static float visible_conf(const float kp[EG_KEYPOINT_COUNT][3], int index)
{
    if (!in_frame(kp, index)) {
        return 0.0f;
    }
    return clamp01(kp[index][2]);
}

static float max3(float a, float b, float c)
{
    float m = a > b ? a : b;
    return m > c ? m : c;
}

// 人体几何合理性：关键点置信度高只是必要条件，仍需排除“幻觉关键点”。
// 实测空椅/遮挡样本：头肩 5 点中超过 0.35 的点数 ≤ 1，或塌缩成一点（肩宽 ~0.006）；
// 真实坐姿人体：5 点全部 > 0.35、肩宽 0.167~0.397、离散度 ~0.18~0.21。
// 这里用三项几何特征判别：
//   1. 头/肩 5 点中至少 2 点置信度超过 EG_PRESENCE_CONF；
//   2. 双肩均有效时，肩宽在合理区间内；
//   3. 有效证据点的空间离散度（到质心的平均距离）足够大。
// 只使用头部与肩部共 5 点，不使用手腕（手腕位置不稳定、可能因抬手而塌缩）。
static bool has_plausible_geometry(const float kp[EG_KEYPOINT_COUNT][3])
{
    float sum_y = 0.0f, sum_x = 0.0f;
    float pts_y[5], pts_x[5];
    int count = 0;
    const int indices[5] = {EG_KP_NOSE, EG_KP_LEFT_EAR, EG_KP_RIGHT_EAR,
                            EG_KP_LEFT_SHOULDER, EG_KP_RIGHT_SHOULDER};
    for (int i = 0; i < 5; ++i) {
        const int idx = indices[i];
        const float conf = visible_conf(kp, idx);
        if (conf <= EG_PRESENCE_CONF) {
            continue;
        }
        pts_y[count] = kp[idx][0];
        pts_x[count] = kp[idx][1];
        sum_y += kp[idx][0];
        sum_x += kp[idx][1];
        ++count;
    }
    if (count < 2) {
        return false;
    }

    // 双肩均有效时校验肩宽（最强判别特征：空椅幻觉关键点会塌缩到同一点）。
    const float left_shoulder = visible_conf(kp, EG_KP_LEFT_SHOULDER);
    const float right_shoulder = visible_conf(kp, EG_KP_RIGHT_SHOULDER);
    if (left_shoulder > EG_PRESENCE_CONF && right_shoulder > EG_PRESENCE_CONF) {
        const float shoulder_width =
            dist2d(kp[EG_KP_LEFT_SHOULDER][0], kp[EG_KP_LEFT_SHOULDER][1],
                   kp[EG_KP_RIGHT_SHOULDER][0], kp[EG_KP_RIGHT_SHOULDER][1]);
        if (shoulder_width < EG_PRESENCE_MIN_SHOULDER_WIDTH ||
            shoulder_width > EG_PRESENCE_MAX_SHOULDER_WIDTH) {
            return false;
        }
    }

    // 离散度：有效证据点到质心的平均距离。
    const float cy = sum_y / (float)count;
    const float cx = sum_x / (float)count;
    float spread_sum = 0.0f;
    for (int i = 0; i < count; ++i) {
        spread_sum += dist2d(pts_y[i], pts_x[i], cy, cx);
    }
    const float spread = spread_sum / (float)count;
    return spread >= EG_PRESENCE_MIN_SPREAD;
}

PresenceResult Presence_Evaluate(const float kp[EG_KEYPOINT_COUNT][3])
{
    PresenceResult result = {PRESENCE_EVIDENCE_NONE, 0.0f, false};
    if (kp == NULL) {
        return result;
    }

    const int indices[5] = {0, 3, 4, 5, 6};
    for (int i = 0; i < 5; ++i) {
        const int k = indices[i];
        if (!isfinite(kp[k][0]) || !isfinite(kp[k][1]) ||
            !isfinite(kp[k][2]) || kp[k][2] < 0.0f || kp[k][2] > 1.0f) {
            return result;
        }
        // 高分但落在 padding/图像外的点意味着观测矛盾，不是无人。
        if (kp[k][2] >= EG_PRESENCE_CONF && !in_frame(kp, k)) {
            return result;
        }
    }

    const float nose = visible_conf(kp, EG_KP_NOSE);
    const float left_ear = visible_conf(kp, EG_KP_LEFT_EAR);
    const float right_ear = visible_conf(kp, EG_KP_RIGHT_EAR);
    const float left_shoulder = visible_conf(kp, EG_KP_LEFT_SHOULDER);
    const float right_shoulder = visible_conf(kp, EG_KP_RIGHT_SHOULDER);

    // 1. 头肩联合评分（不使用手腕，不使用 7 点平均）：
    //    H = max(鼻尖, 左耳, 右耳)
    //    S = 0.6*max(左肩,右肩) + 0.4*min(左肩,右肩)
    //    P = 0.45*H + 0.55*S
    const float head_score = max3(nose, left_ear, right_ear);
    const float shoulder_max =
        left_shoulder > right_shoulder ? left_shoulder : right_shoulder;
    const float shoulder_min =
        left_shoulder < right_shoulder ? left_shoulder : right_shoulder;
    const float shoulder_score = 0.6f * shoulder_max + 0.4f * shoulder_min;
    const float score = 0.45f * head_score + 0.55f * shoulder_score;
    result.confidence = clamp01(score);

    result.geometry_ok = has_plausible_geometry(kp);
    // 低分无人候选独立于几何门控；几何失败本身永远不证明离席。
    const float strongest = max3(head_score, left_shoulder, right_shoulder);
    if (score <= EG_PRESENCE_ABSENT_THRESHOLD && strongest < EG_PRESENCE_CONF) {
        result.evidence = PRESENCE_EVIDENCE_ABSENT;
    } else if (result.geometry_ok && score >= EG_PRESENCE_PRESENT_THRESHOLD) {
        result.evidence = PRESENCE_EVIDENCE_PRESENT;
    }
    return result;
}
