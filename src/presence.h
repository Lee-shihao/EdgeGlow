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

// 关键点证据阈值：用于几何合理性筛选（头部/肩部点上该阈值才算有效证据点）。
#define EG_PRESENCE_CONF 0.35f

// 画面亮度可用区间；区间外的观测不可用于确认在位或离席。
// 低于下限为近全黑/遮挡，高于上限为 AE 过曝瞬态。
#define EG_PRESENCE_MIN_SAMPLE_LUMA 10.0f
#define EG_PRESENCE_MAX_SAMPLE_LUMA 235.0f

// 启发式头肩评分，不是校准后的概率。阈值需用独立真人样本验证。
//   P >= 0.38          -> 在位证据
//   P <= 0.15          -> 不在位证据
//   0.15 < P < 0.38    -> 未知，不结算工作或休息
// 真实样本实测：真人坐姿 P=0.52~0.82；空椅/遮挡 P=0.14~0.30（几何均不合格）。
#define EG_PRESENCE_PRESENT_THRESHOLD 0.38f
#define EG_PRESENCE_ABSENT_THRESHOLD 0.15f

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

// UNKNOWN 表示证据不足或正在确认；不能计作工作或休息。
typedef enum PresenceState {
    PRESENCE_PRESENT = 0,   // 有人体存在证据（工作负荷增长）
    PRESENCE_ABSENT,
    PRESENCE_UNKNOWN
} PresenceState;

// 单次采样的证据等级（三档，双阈值 + 迟滞）：
//   PRESENT -> 连续 2 次确认在位
//   ABSENT  -> 连续 2 次确认离席
//   NONE    -> 中间区间：清零切换计数，进入未知
typedef enum PresenceEvidence {
    PRESENCE_EVIDENCE_NONE = 0,
    PRESENCE_EVIDENCE_PRESENT,
    PRESENCE_EVIDENCE_ABSENT
} PresenceEvidence;

typedef struct PresenceResult {
    PresenceEvidence evidence;   // 单次采样证据
    float confidence;            // 头肩联合评分 P [0, 1]
    bool geometry_ok;            // 关键点空间位置是否合理
} PresenceResult;

// 根据上半身关键点判断在位证据（MoveNet 头部 + 双肩联合评分 + 双阈值）。
// 仅使用 5 个关键点：鼻尖(0)、左耳(3)、右耳(4)、左肩(5)、右肩(6)；
// 不使用手腕，不使用 7 点平均置信度。
//   H = max(N, EL, ER)
//   S = 0.6 * max(SL, SR) + 0.4 * min(SL, SR)
//   P = 0.45 * H + 0.55 * S
// 几何异常仅输出 NONE；只有整体低置信才生成无人候选，仍需连续确认。
PresenceResult Presence_Evaluate(const float kp[EG_KEYPOINT_COUNT][3]);

// 坐标、分数均有限且位于有效图像内。质量门控按具体部位调用。
bool Presence_KeypointValid(const float kp[EG_KEYPOINT_COUNT][3], int index, float min_score);
bool Presence_ImageUsable(float avg_luma);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_PRESENCE_H */
