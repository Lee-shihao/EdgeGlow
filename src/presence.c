#include "presence.h"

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

static bool in_frame(const float kp[EG_KEYPOINT_COUNT][3], int index)
{
    return kp[index][1] >= 0.0f && kp[index][1] <= 1.0f &&
           kp[index][0] >= 0.0f && kp[index][0] <= 1.0f;
}

PresenceResult Presence_Evaluate(const float kp[EG_KEYPOINT_COUNT][3], float avg_luma)
{
    PresenceResult result = {PRESENCE_UNKNOWN, 0.0f, false};
    if (kp == NULL) {
        return result;
    }

    // 近全黑/画面被遮挡（低于下限）或 AE 过曝瞬态（高于上限）：画面不可用，
    // 不做任何判判断，工作负荷冻结（不增长也不恢复）。
    if (avg_luma < EG_PRESENCE_BLIND_LUMA ||
        avg_luma > EG_PRESENCE_OVEREXPOSED_LUMA) {
        return result;
    }
    result.image_usable = true;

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

    if (head_strength > 0.0f || shoulder_strength > 0.0f) {
        // 综合证据强度：头部与肩部各占一半权重（按超过阈值的幅度归一化）。
        const float evidence = 0.5f * head_strength + 0.5f * shoulder_strength;
        result.state = PRESENCE_PRESENT;
        result.confidence = clamp01(0.5f + 0.5f * evidence);
        return result;
    }

    // 无任何头部/肩部人体证据。默认保守输出 UNKNOWN；只有上半身 7 点平均置信度
    // 低于底噪门槛时才认为是可靠的无人证据。
    const float upper_sum = nose + left_ear + right_ear + left_shoulder + right_shoulder +
                            clamp01(kp[EG_KP_LEFT_WRIST][2]) +
                            clamp01(kp[EG_KP_RIGHT_WRIST][2]);
    const float avg_confidence = upper_sum / 7.0f;
    if (avg_confidence < EG_ABSENT_CONF) {
        result.state = PRESENCE_ABSENT;
        result.confidence = clamp01((EG_ABSENT_CONF - avg_confidence) / EG_ABSENT_CONF);
    }
    return result;
}
