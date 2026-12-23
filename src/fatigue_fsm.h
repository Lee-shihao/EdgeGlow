#ifndef EDGEGLOW_FATIGUE_FSM_H
#define EDGEGLOW_FATIGUE_FSM_H

#include <stdbool.h>
#include <stddef.h>

#define EG_KEYPOINT_COUNT 17
#define EG_STIFFNESS_WINDOW 38

// 内置久坐节律（工效学 30–60 分钟连续坐姿上限内取 50 分钟；
// 10 分钟有效休息使疲劳完整清零，工作/恢复速率 5:1）。固定协议值，不开放配置覆盖。
#define EG_WORK_DURATION_SEC 3000
#define EG_REST_DURATION_SEC 600

#ifdef __cplusplus
extern "C" {
#endif

typedef enum FsmState {
    FSM_NORMAL_WORK = 0,
    FSM_SLOUCHING = 1,
    FSM_AWAY_RESTING = 2
} FsmState;

typedef struct PoseDescriptor {
    float shoulder_width;   // 双肩归一化间距，前倾指标
    float neck_dy;          // 鼻尖到双肩中点垂直距离，低头指标
    float center_x;         // 双肩中点 X，僵硬度指标
    float center_y;         // 双肩中点 Y，僵硬度指标
    float nose_x;           // 鼻尖 X，僵硬度辅助特征
    float nose_y;           // 鼻尖 Y，僵硬度辅助特征
    float avg_confidence;   // 七个上半身关键点的平均置信度
    bool  present;          // 是否在位
    bool  stretching;       // 是否检测到伸懒腰
} PoseDescriptor;

typedef struct FatigueFlags {
    bool leaning;
    bool head_down;
    bool stiff;
} FatigueFlags;

// 采样可信度分级：将"确认无人"与"低置信/暗光"严格区分。
typedef enum SampleVerdict {
    SAMPLE_OK = 0,        // 上半身姿态可用，正常积分
    SAMPLE_UNCERTAIN,     // 暗光/低置信/几何不可信，不改变疲劳或状态
    SAMPLE_ABSENT         // 光照正常且无人体响应，确认离开，进入恢复
} SampleVerdict;

typedef struct FatigueFSM {
    float fatigue_score;
    float work_duration_sec;
    float rest_duration_sec;
    float base_shoulder_width;
    float base_neck_dy;
    bool  has_baseline;

    int   away_sample_count;
    int   present_sample_count;   // 连续在位帧计数：避免单帧抖动清零离席恢复进度
    float away_elapsed_sec;
    FsmState last_state;
    FatigueFlags last_flags;

    int   ring_head;
    int   ring_count;
    float ring_x[EG_STIFFNESS_WINDOW];
    float ring_y[EG_STIFFNESS_WINDOW];
    float ring_nose_x[EG_STIFFNESS_WINDOW];
    float ring_nose_y[EG_STIFFNESS_WINDOW];
    float ring_shoulder_w[EG_STIFFNESS_WINDOW];
} FatigueFSM;

void FatigueFSM_Init(FatigueFSM* fsm, float work_duration_sec, float rest_duration_sec);
void FatigueFSM_Reset(FatigueFSM* fsm);
void FatigueFSM_SetScore(FatigueFSM* fsm, float score);
void FatigueFSM_SetBaseline(FatigueFSM* fsm, float shoulder_width, float neck_dy);
float FatigueFSM_GetScore(const FatigueFSM* fsm);

// kp[i][0] = y, kp[i][1] = x, kp[i][2] = score，坐标均归一化到 [0,1]。
void FatigueFSM_ComputePose(const float kp[EG_KEYPOINT_COUNT][3], PoseDescriptor* out);

// 姿态可信度闸门：仅依据上半身 7 点置信度与几何合理性，不引入被遮挡的下半身分数。
bool FatigueFSM_IsPoseUsable(const PoseDescriptor* pose);

// 采样分级：把"确认无人"与"低置信/暗光"分离，避免低置信时误衰减疲劳。
SampleVerdict FatigueFSM_ClassifySample(const PoseDescriptor* pose, float avg_luma);

// dt 为采样周期（秒）。返回 false 表示入参非法。
bool FatigueFSM_Update(FatigueFSM* fsm, const PoseDescriptor* pose, float dt, FsmState* out_state);

// 不确定采样：不积分、不衰减、不切换可观察状态。
void FatigueFSM_TickUnknown(FatigueFSM* fsm, float dt, FsmState* out_state);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_FATIGUE_FSM_H */
