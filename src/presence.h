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

// 关键点存在证据阈值：头部或肩部关键点置信度高于该值即视为存在人体证据。
#define EG_PRESENCE_CONF 0.35f

// 画面亮度可用区间（仅用于诊断/UI 提示，不参与在位判定）：
// 低于下限为近全黑/遮挡，高于上限为 AE 过曝瞬态。
#define EG_PRESENCE_MIN_SAMPLE_LUMA 10.0f
#define EG_PRESENCE_MAX_SAMPLE_LUMA 235.0f

// 几何合理性（基于真实样本统计，见按“空椅/人体”分离的实验）：
// 空椅/背景上的“幻觉关键点”位置高度塌缩（肩宽实测 0.005~0.008），
// 真实坐姿人体肩宽实测 0.167~0.397。除关键点本身的置信度外，还须要求
// 关键点构成合理的人体几何，避免把椅子/显示器等背景特征误判为人体。
//
// 肩宽下界：低于此值视为关键点塌缩，不能作为人体存在证据。
#define EG_PRESENCE_MIN_SHOULDER_WIDTH 0.10f
// 肩宽上界：超过此值视为几何异常（单人上半身撑满画面的极端情况）。
#define EG_PRESENCE_MAX_SHOULDER_WIDTH 0.95f
// 头部/肩部关键点离散度下界：5 点与其质心的平均距离。
// 塌缩样本几乎为 0；真实坐姿人体显著大于此值。
#define EG_PRESENCE_MIN_SPREAD 0.04f

// 在位判定只有两种状态：在（PRESENT）/ 不在（ABSENT）。
// 不存在“不确定/UNKNOWN”：任一采样必须给出明确结论。
//  - 证据不足以证明「人体存在」（几何不合理、关键点全缺失）时，结论为不在；
//  - 画面质量异常（过曝瞬态）在进入本层之前由摄像头预热层重试/丢弃，
//    不会以不可用画面进入判定。
typedef enum PresenceState {
    PRESENCE_PRESENT = 0,   // 有人体存在证据（工作负荷增长）
    PRESENCE_ABSENT         // 无人体存在证据（离席恢复）
} PresenceState;

typedef struct PresenceResult {
    PresenceState state;
    float confidence;       // 人体存在的综合证据强度 [0, 1]（非平均关键点置信度）
} PresenceResult;

// 根据上半身关键点判断是否有人。
// 仅使用头部与肩部证据；手腕置信度不参与是否在位的判断。
// 姿态质量差不等于离席；关键点几何不可信时不判为在位。
PresenceResult Presence_Evaluate(const float kp[EG_KEYPOINT_COUNT][3]);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_PRESENCE_H */
