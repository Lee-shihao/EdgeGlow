#ifndef EDGEGLOW_PRESENCE_H
#define EDGEGLOW_PRESENCE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// COCO 上半身关键点索引（MoveNet Lightning 输出顺序）。
enum {
    EG_KP_NOSE = 0,
    EG_KP_LEFT_EAR = 3,
    EG_KP_RIGHT_EAR = 4,
    EG_KP_LEFT_SHOULDER = 5,
    EG_KP_RIGHT_SHOULDER = 6,
    EG_KP_LEFT_WRIST = 9,
    EG_KP_RIGHT_WRIST = 10
};

#define EG_KEYPOINT_COUNT 17

// 视觉可信度下限：平均亮度低于该值视为画面不可用（近全黑/遮挡）。
#define EG_PRESENCE_BLIND_LUMA 10.0f
// 视觉可信度上限：平均亮度高于该值视为 AE 过曝瞬态（遮挡移开后高增益回落中），
// 此时既不能判在位也不能判离席，输出 UNKNOWN 冻结工作负荷。
#define EG_PRESENCE_OVEREXPOSED_LUMA 235.0f
// 关键点存在证据阈值：头部或肩部关键点置信度高于该值即视为存在人体证据。
#define EG_PRESENCE_CONF 0.35f
// 无人证据置信度上限：上半身 7 点平均置信度低于该值且无人体证据时，视为可靠的无人证据。
#define EG_ABSENT_CONF 0.35f

typedef enum PresenceState {
    PRESENCE_PRESENT = 0,   // 有可靠人体在位证据，工作负荷增长
    PRESENCE_ABSENT,        // 有可靠无人证据，工作负荷恢复
    PRESENCE_UNKNOWN        // 画面或模型证据不足，负荷冻结
} PresenceState;

typedef struct PresenceResult {
    PresenceState state;
    float confidence;       // 人体存在的综合证据强度 [0, 1]（非平均关键点置信度）
    bool image_usable;      // 画面亮度可用且关键点证据足以做出判断
} PresenceResult;

// 根据上半身关键点与画面平均亮度判断在位状态。
// 仅使用头部与肩部证据；手腕置信度不参与是否在位的判断。
// 姿态质量差不等于离席；关键点不可用不等于休息。
PresenceResult Presence_Evaluate(const float kp[EG_KEYPOINT_COUNT][3], float avg_luma);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_PRESENCE_H */
