#ifndef EDGEGLOW_POSTURE_H
#define EDGEGLOW_POSTURE_H

#include "presence.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

// 静态姿态（低活动）检测窗口：38 帧关键点方差。
#define EG_STATIC_WINDOW 38

// 姿态可用性门槛：只约束姿态分析，不影响是否在位的判断。
#define EG_POSE_USABLE_CONF 0.35f

typedef struct PoseDescriptor {
    float shoulder_width;   // 双肩归一化间距，前倾指标
    float neck_dy;          // 鼻尖到双肩中点的垂直距离，低头指标
    float center_x;         // 双肩中点 X，低活动指标
    float center_y;         // 双肩中点 Y，低活动指标
    float nose_x;           // 鼻尖 X，低活动辅助特征
    float nose_y;           // 鼻尖 Y，低活动辅助特征
    float avg_confidence;   // 上半身 7 个关键点的平均置信度
} PoseDescriptor;

typedef struct PostureFlags {
    bool leaning;
    bool head_down;
    bool static_posture;    // 静态姿态（低活动），仅为增强提醒信号
} PostureFlags;

// 任一不良/低活动姿态标志为真。
static inline bool Posture_IsAnyFlag(const PostureFlags* flags)
{
    return flags != NULL && (flags->leaning || flags->head_down || flags->static_posture);
}

typedef struct PostureAnalyzer {
    float base_shoulder_width;
    float base_neck_dy;
    bool  has_baseline;

    int   ring_head;
    int   ring_count;
    float ring_x[EG_STATIC_WINDOW];
    float ring_y[EG_STATIC_WINDOW];
    float ring_nose_x[EG_STATIC_WINDOW];
    float ring_nose_y[EG_STATIC_WINDOW];
    float ring_shoulder_w[EG_STATIC_WINDOW];

    PostureFlags last_flags;
} PostureAnalyzer;

// kp[i][0] = y, kp[i][1] = x, kp[i][2] = score，坐标均归一化到 [0,1]。
void Posture_ComputeDescriptor(const float kp[EG_KEYPOINT_COUNT][3], PoseDescriptor* out);

// 姿态质量门控：仅依据上半身 7 点置信度与几何合理性，不引入下半身分数。
// 只决定姿态分析能否使用，不决定用户是否在位。
bool Posture_IsUsable(const PoseDescriptor* pose);

void Posture_Init(PostureAnalyzer* analyzer);
void Posture_Reset(PostureAnalyzer* analyzer);
void Posture_SetBaseline(PostureAnalyzer* analyzer, float shoulder_width, float neck_dy);

// 分析一帧可用姿态。previous 仅用于保留上一帧的持久化标志
// （前倾/低头不入窗口但保持最近一次结果；静态姿态完全由窗口决定）。
void Posture_Analyze(PostureAnalyzer* analyzer, const PoseDescriptor* pose,
                     PostureFlags* out_flags);

// 清空低活动窗口与瞬时标志（离席/不确定时调用），保留校准基准。
void Posture_ClearTransient(PostureAnalyzer* analyzer);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_POSTURE_H */
