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
    return kp[index][1] >= 0.0f && kp[index][1] <= 1.0f &&
           kp[index][0] >= 0.0f && kp[index][0] <= 1.0f;
}

// 人体几何合理性：关键点置信度高只是必要条件，仍需排除“幻觉关键点”。
// 实测空椅上的误判样本肩宽塌缩到 0.005~0.008（五个关键点几乎重同一点），
// 而真实坐姿人体肩宽 0.167~0.397。这里用两项几何特征判别：
//   1. 双肩间距（肩宽）在合理区间内；
//   2. 头/肩五点的空间离散度（到质心的平均距离）足够大。
// 只使用头部与肩部共 5 点，不使用手腕（手腕位置不稳定、可能因抬手而塌缩）。
static bool has_plausible_geometry(const float kp[EG_KEYPOINT_COUNT][3],
                                   bool shoulder_present)
{
    // 只用存在的证据点计算几何，避免缺失（低置信）的点把质心拉偏。
    float sum_y = 0.0f, sum_x = 0.0f;
    float pts_y[5], pts_x[5];
    int count = 0;
    const int indices[5] = {EG_KP_NOSE, EG_KP_LEFT_EAR, EG_KP_RIGHT_EAR,
                            EG_KP_LEFT_SHOULDER, EG_KP_RIGHT_SHOULDER};
    for (int i = 0; i < 5; ++i) {
        const int idx = indices[i];
        if (clamp01(kp[idx][2]) <= EG_PRESENCE_CONF) {
            continue;
        }
        if (!in_frame(kp, idx)) {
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

    // 双肩均存在时校验肩宽（最强判别特征）。
    if (shoulder_present &&
        clamp01(kp[EG_KP_LEFT_SHOULDER][2]) > EG_PRESENCE_CONF &&
        clamp01(kp[EG_KP_RIGHT_SHOULDER][2]) > EG_PRESENCE_CONF &&
        in_frame(kp, EG_KP_LEFT_SHOULDER) && in_frame(kp, EG_KP_RIGHT_SHOULDER)) {
        const float shoulder_width =
            dist2d(kp[EG_KP_LEFT_SHOULDER][0], kp[EG_KP_LEFT_SHOULDER][1],
                   kp[EG_KP_RIGHT_SHOULDER][0], kp[EG_KP_RIGHT_SHOULDER][1]);
        if (shoulder_width < EG_PRESENCE_MIN_SHOULDER_WIDTH ||
            shoulder_width > EG_PRESENCE_MAX_SHOULDER_WIDTH) {
            return false;
        }
    }

    // 离散度：五点（实际存在的点）到质心的平均距离。
    // 只有头部证据（肩部全低）时头部的 3 点也能形成离散度；只有肩部证据时同理。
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
    PresenceResult result = {PRESENCE_ABSENT, 0.0f};
    if (kp == NULL) {
        return result;
    }

    const float nose = clamp01(kp[EG_KP_NOSE][2]);
    const float left_ear = clamp01(kp[EG_KP_LEFT_EAR][2]);
    const float right_ear = clamp01(kp[EG_KP_RIGHT_EAR][2]);
    const float left_shoulder = clamp01(kp[EG_KP_LEFT_SHOULDER][2]);
    const float right_shoulder = clamp01(kp[EG_KP_RIGHT_SHOULDER][2]);

    // 人体存在证据 = 头部（鼻尖/双耳）或肩部（双肩）任一关键点超过存在阈值。
    // 头部与肩部分开累计、不要求同时成立：单侧肩部遮挡、低头或转头时仍保留
    // 另一类证据；手腕置信度不参与是否在位的判断。
    float head_strength = 0.0f;
    if (in_frame(kp, EG_KP_NOSE) && nose > EG_PRESENCE_CONF) {
        head_strength = nose - EG_PRESENCE_CONF;
    }
    const float ears[2] = {left_ear, right_ear};
    for (int i = 0; i < 2; ++i) {
        if (in_frame(kp, i == 0 ? EG_KP_LEFT_EAR : EG_KP_RIGHT_EAR) &&
            ears[i] > EG_PRESENCE_CONF) {
            const float strength = ears[i] - EG_PRESENCE_CONF;
            if (strength > head_strength) {
                head_strength = strength;
            }
        }
    }

    float shoulder_strength = 0.0f;
    const float shoulders[2] = {left_shoulder, right_shoulder};
    for (int i = 0; i < 2; ++i) {
        if (in_frame(kp, i == 0 ? EG_KP_LEFT_SHOULDER : EG_KP_RIGHT_SHOULDER) &&
            shoulders[i] > EG_PRESENCE_CONF) {
            const float strength = shoulders[i] - EG_PRESENCE_CONF;
            if (strength > shoulder_strength) {
                shoulder_strength = strength;
            }
        }
    }

    // 关键点置信度达标只是必要条件：还需关键点构成合理人体几何，
    // 否则（空椅/背景上的塌缩“幻觉关键点”）不构成人体存在证据。
    if ((head_strength > 0.0f || shoulder_strength > 0.0f) &&
        has_plausible_geometry(kp, shoulder_strength > 0.0f)) {
        const float evidence = 0.5f * head_strength + 0.5f * shoulder_strength;
        result.state = PRESENCE_PRESENT;
        result.confidence = clamp01(0.5f + 0.5f * evidence);
        return result;
    }

    // 其余情况一律为不在：没有可信的人体存在证据。
    result.state = PRESENCE_ABSENT;
    result.confidence = 0.0f;
    return result;
}
