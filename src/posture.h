#ifndef EDGEGLOW_POSTURE_H
#define EDGEGLOW_POSTURE_H
#include "presence.h"
#include <stdbool.h>
#include <stddef.h>
#define EG_STATIC_WINDOW 320
#define EG_STATIC_DURATION_SEC 300.0f
#define EG_POSE_USABLE_CONF 0.35f
#ifdef __cplusplus
extern "C" {
#endif
typedef struct PoseDescriptor {
    float shoulder_width, neck_dy, center_x, center_y, nose_x, nose_y;
    float avg_confidence;
    float nose_confidence, left_shoulder_confidence, right_shoulder_confidence;
} PoseDescriptor;
typedef struct PostureFlags {
    bool leaning, head_down, static_posture;
} PostureFlags;
static inline bool Posture_IsPoor(const PostureFlags* f) { return f && (f->leaning || f->head_down); }
static inline bool Posture_IsAnyFlag(const PostureFlags* f) { return f && (Posture_IsPoor(f) || f->static_posture); }
typedef struct PostureLatch {
    bool candidate, active;
    float elapsed;
} PostureLatch;
typedef struct PostureAnalyzer {
    float base_shoulder_width, base_neck_dy;
    bool has_baseline, has_previous;
    int ring_head, ring_count;
    float ring_x[EG_STATIC_WINDOW], ring_y[EG_STATIC_WINDOW];
    float ring_nose_x[EG_STATIC_WINDOW], ring_nose_y[EG_STATIC_WINDOW];
    float ring_shoulder_w[EG_STATIC_WINDOW], ring_dt[EG_STATIC_WINDOW];
    PostureLatch leaning, head_down;
    PostureFlags last_flags;
} PostureAnalyzer;
// 坐标使用等比例图像单位；调用方已验证有效图像边界。
void Posture_ComputeDescriptor(const float kp[EG_KEYPOINT_COUNT][3], PoseDescriptor* out);
bool Posture_IsUsable(const PoseDescriptor* pose);
bool Posture_IsHeadUsable(const PoseDescriptor* pose);
bool Posture_BaselineValid(float shoulder_width, float neck_dy);
void Posture_Init(PostureAnalyzer* analyzer);
void Posture_Reset(PostureAnalyzer* analyzer);
bool Posture_SetBaseline(PostureAnalyzer* analyzer, float shoulder_width, float neck_dy);
void Posture_Analyze(PostureAnalyzer* analyzer, const PoseDescriptor* pose,
                     float dt_sec, PostureFlags* out_flags);
void Posture_ClearTransient(PostureAnalyzer* analyzer);
#ifdef __cplusplus
}
#endif
#endif
