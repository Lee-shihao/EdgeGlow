#include "test_framework.h"

#include "fatigue_fsm.h"

#include <cmath>
#include <cstring>

namespace {

void SetKeypoint(float kp[EG_KEYPOINT_COUNT][3], int index, float y, float x, float score)
{
    kp[index][0] = y;
    kp[index][1] = x;
    kp[index][2] = score;
}

void MakeDefaultKeypoints(float kp[EG_KEYPOINT_COUNT][3])
{
    memset(kp, 0, sizeof(float) * EG_KEYPOINT_COUNT * 3);
    SetKeypoint(kp, 0, 0.30f, 0.50f, 0.90f);  // nose
    SetKeypoint(kp, 3, 0.29f, 0.44f, 0.80f);  // left ear
    SetKeypoint(kp, 4, 0.29f, 0.56f, 0.80f);  // right ear
    SetKeypoint(kp, 5, 0.55f, 0.40f, 0.90f);  // left shoulder
    SetKeypoint(kp, 6, 0.55f, 0.60f, 0.90f);  // right shoulder
    SetKeypoint(kp, 9, 0.75f, 0.30f, 0.70f);  // left wrist
    SetKeypoint(kp, 10, 0.75f, 0.70f, 0.70f); // right wrist
}

PoseDescriptor MakePose()
{
    PoseDescriptor pose = {};
    pose.shoulder_width = 0.20f;
    pose.neck_dy = 0.12f;
    pose.center_x = 0.50f;
    pose.center_y = 0.55f;
    pose.nose_x = 0.50f;
    pose.nose_y = 0.30f;
    pose.avg_confidence = 0.90f;
    pose.present = true;
    pose.stretching = false;
    return pose;
}

} // namespace

TEST_CASE(FatigueFSM_ComputePose_NormalPose)
{
    float kp[EG_KEYPOINT_COUNT][3];
    MakeDefaultKeypoints(kp);

    PoseDescriptor pose = {};
    FatigueFSM_ComputePose(kp, &pose);

    CHECK_NEAR(pose.shoulder_width, 0.20f, 1e-5f);
    CHECK_NEAR(pose.neck_dy, 0.25f, 1e-5f);
    CHECK_NEAR(pose.center_x, 0.50f, 1e-5f);
    CHECK_NEAR(pose.center_y, 0.55f, 1e-5f);
    CHECK_NEAR(pose.nose_x, 0.50f, 1e-5f);
    CHECK_NEAR(pose.nose_y, 0.30f, 1e-5f);
    CHECK_NEAR(pose.avg_confidence, 5.7f / 7.0f, 1e-5f);
    CHECK_TRUE(pose.present);
    CHECK_FALSE(pose.stretching);
}

TEST_CASE(FatigueFSM_ComputePose_NullArgumentsAreSafe)
{
    FatigueFSM_ComputePose(nullptr, nullptr);
    float kp[EG_KEYPOINT_COUNT][3];
    MakeDefaultKeypoints(kp);
    FatigueFSM_ComputePose(kp, nullptr);
    PoseDescriptor pose = {};
    FatigueFSM_ComputePose(nullptr, &pose);
}

TEST_CASE(FatigueFSM_ComputePose_PresenceThresholds)
{
    float kp[EG_KEYPOINT_COUNT][3];
    PoseDescriptor pose = {};

    // Both shoulders must be strictly above 0.35.
    MakeDefaultKeypoints(kp);
    kp[5][2] = 0.35f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.present);

    MakeDefaultKeypoints(kp);
    kp[6][2] = 0.35f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.present);

    // Ears must also be strictly above 0.35.
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.10f;
    kp[3][2] = 0.35f;
    kp[4][2] = 0.10f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.present);

    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.10f;
    kp[3][2] = 0.10f;
    kp[4][2] = 0.35f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.present);

    // Shoulders above threshold, but all head keypoints at/below threshold.
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.35f;
    kp[3][2] = 0.20f;
    kp[4][2] = 0.20f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.present);

    // Nose above threshold is sufficient.
    MakeDefaultKeypoints(kp);
    kp[3][2] = 0.0f;
    kp[4][2] = 0.0f;
    kp[0][2] = 0.36f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_TRUE(pose.present);

    // Either ear above threshold is sufficient when nose is low.
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.10f;
    kp[3][2] = 0.36f;
    kp[4][2] = 0.10f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_TRUE(pose.present);

    kp[3][2] = 0.10f;
    kp[4][2] = 0.36f;
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_TRUE(pose.present);
}

TEST_CASE(FatigueFSM_ComputePose_StretchingRules)
{
    float kp[EG_KEYPOINT_COUNT][3];
    PoseDescriptor pose = {};
    MakeDefaultKeypoints(kp);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Both wrists above nose with sufficient confidence.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.20f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.20f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_TRUE(pose.stretching);

    // Confidence must be strictly greater than 0.50.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.20f, 0.30f, 0.50f);
    SetKeypoint(kp, 10, 0.20f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Wrist at the same height as nose is not "above".
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.30f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.30f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Only one wrist above nose.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.20f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.40f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Left wrist below nose, right wrist above: fails the left-height condition.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.40f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.20f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Right wrist confidence at/below threshold while left is confident.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.20f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.20f, 0.70f, 0.50f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Each wrist height must be strictly above the nose.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.30f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.20f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.20f, 0.30f, 0.60f);
    SetKeypoint(kp, 10, 0.30f, 0.70f, 0.60f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_FALSE(pose.stretching);

    // Confidence between 0.50 and 0.55 is still acceptable.
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 9, 0.20f, 0.30f, 0.52f);
    SetKeypoint(kp, 10, 0.20f, 0.70f, 0.52f);
    FatigueFSM_ComputePose(kp, &pose);
    CHECK_TRUE(pose.stretching);
}

TEST_CASE(FatigueFSM_Init_DefaultsAndValidation)
{
    FatigueFSM fsm = {};
    FatigueFSM_Init(&fsm, 0.0f, 0.0f);
    CHECK_NEAR(fsm.work_duration_sec, 3000.0f, 1e-4f);
    CHECK_NEAR(fsm.rest_duration_sec, 600.0f, 1e-4f);
    CHECK_NEAR(fsm.base_shoulder_width, 0.20f, 1e-5f);
    CHECK_NEAR(fsm.base_neck_dy, 0.12f, 1e-5f);
    CHECK_FALSE(fsm.has_baseline);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_EQ((int)fsm.last_state, (int)FSM_NORMAL_WORK);
    CHECK_EQ(fsm.ring_count, 0);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_FALSE(fsm.last_flags.leaning);
    CHECK_FALSE(fsm.last_flags.head_down);
    CHECK_FALSE(fsm.last_flags.stiff);

    FatigueFSM custom = {};
    FatigueFSM_Init(&custom, 100.0f, 50.0f);
    CHECK_NEAR(custom.work_duration_sec, 100.0f, 1e-5f);
    CHECK_NEAR(custom.rest_duration_sec, 50.0f, 1e-5f);

    // Duration exactly 1.0 is not greater than the 1.0 threshold -> defaults.
    FatigueFSM boundary = {};
    FatigueFSM_Init(&boundary, 1.0f, 1.0f);
    CHECK_NEAR(boundary.work_duration_sec, 3000.0f, 1e-4f);
    CHECK_NEAR(boundary.rest_duration_sec, 600.0f, 1e-4f);

    FatigueFSM_Init(nullptr, 100.0f, 50.0f);
}

TEST_CASE(FatigueFSM_BaselineAndScoreAccessors)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);

    FatigueFSM_SetBaseline(nullptr, 0.25f, 0.15f);
    FatigueFSM_SetBaseline(&fsm, 0.0f, 0.15f);
    FatigueFSM_SetBaseline(&fsm, 0.25f, 0.0f);
    FatigueFSM_SetBaseline(&fsm, -0.25f, -0.15f);
    CHECK_FALSE(fsm.has_baseline);
    CHECK_NEAR(fsm.base_shoulder_width, 0.20f, 1e-5f);

    FatigueFSM_SetBaseline(&fsm, 0.25f, 0.15f);
    CHECK_TRUE(fsm.has_baseline);
    CHECK_NEAR(fsm.base_shoulder_width, 0.25f, 1e-5f);
    CHECK_NEAR(fsm.base_neck_dy, 0.15f, 1e-5f);

    fsm.fatigue_score = 42.5f;
    CHECK_NEAR(FatigueFSM_GetScore(&fsm), 42.5f, 1e-5f);
    CHECK_NEAR(FatigueFSM_GetScore(nullptr), 0.0f, 1e-6f);
}

TEST_CASE(FatigueFSM_Update_InvalidArguments)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    PoseDescriptor pose = MakePose();
    FsmState state = FSM_AWAY_RESTING;
    const float before = fsm.fatigue_score;

    CHECK_FALSE(FatigueFSM_Update(nullptr, &pose, 8.0f, &state));
    CHECK_FALSE(FatigueFSM_Update(&fsm, nullptr, 8.0f, &state));
    CHECK_FALSE(FatigueFSM_Update(nullptr, nullptr, 8.0f, nullptr));
    CHECK_FALSE(FatigueFSM_Update(&fsm, &pose, 8.0f, nullptr));
    CHECK_FALSE(FatigueFSM_Update(&fsm, &pose, 0.0f, &state));
    CHECK_FALSE(FatigueFSM_Update(&fsm, &pose, -1.0f, &state));
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.fatigue_score, before, 1e-6f);
}

TEST_CASE(FatigueFSM_Update_NormalAccumulation)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 2700.0f, 180.0f);
    PoseDescriptor pose = MakePose();
    FsmState state = FSM_SLOUCHING;

    CHECK_TRUE(FatigueFSM_Update(&fsm, &pose, 8.0f, &state));
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 100.0f / 2700.0f * 8.0f, 1e-5f);
    CHECK_EQ(fsm.ring_count, 1);
    CHECK_FALSE(fsm.last_flags.leaning);
    CHECK_FALSE(fsm.last_flags.head_down);
    CHECK_FALSE(fsm.last_flags.stiff);

    CHECK_TRUE(FatigueFSM_Update(&fsm, &pose, 8.0f, &state));
    CHECK_NEAR(fsm.fatigue_score, 100.0f / 2700.0f * 16.0f, 1e-5f);
    CHECK_EQ(fsm.ring_count, 2);
}

TEST_CASE(FatigueFSM_Update_LeaningDetection)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    PoseDescriptor pose = MakePose();
    FsmState state = FSM_NORMAL_WORK;

    // 0.22 < 1.15 * 0.20 is not leaning.
    pose.shoulder_width = 0.22f;
    CHECK_TRUE(FatigueFSM_Update(&fsm, &pose, 8.0f, &state));
    CHECK_FALSE(fsm.last_flags.leaning);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 8.0f, 1e-4f);

    // 0.24 > 1.15 * 0.20 triggers leaning and 1.5x accumulation.
    pose.shoulder_width = 0.24f;
    CHECK_TRUE(FatigueFSM_Update(&fsm, &pose, 8.0f, &state));
    CHECK_TRUE(fsm.last_flags.leaning);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);
    CHECK_NEAR(fsm.fatigue_score, 8.0f + 12.0f, 1e-4f);

    // Boundary: shoulder == 1.15 * base is not leaning (strict >).
    FatigueFSM boundary;
    FatigueFSM_Init(&boundary, 100.0f, 180.0f);
    PoseDescriptor edge = MakePose();
    edge.shoulder_width = 1.15f * 0.20f;
    CHECK_TRUE(FatigueFSM_Update(&boundary, &edge, 1.0f, &state));
    CHECK_FALSE(boundary.last_flags.leaning);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
}

TEST_CASE(FatigueFSM_Update_HeadDownAbsoluteAndRatio)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    FatigueFSM_SetBaseline(&fsm, 0.20f, 0.12f);
    PoseDescriptor pose = MakePose();
    FsmState state = FSM_NORMAL_WORK;

    // Clearly below 0.78 * 0.12 -> head down.
    pose.shoulder_width = 0.20f;
    pose.neck_dy = 0.09f;
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_TRUE(fsm.last_flags.head_down);
    CHECK_FALSE(fsm.last_flags.leaning);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);

    // Clearly above both thresholds -> normal.
    pose.neck_dy = 0.11f;
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_FALSE(fsm.last_flags.head_down);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // Ratio-only branch: absolute threshold passes but neck/shoulder ratio is low.
    // base ratio = 0.6; 0.098 / 0.22 = 0.445 < 0.468, while 0.098 > 0.0936.
    pose.shoulder_width = 0.22f;
    pose.neck_dy = 0.098f;
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_FALSE(fsm.last_flags.leaning);
    CHECK_TRUE(fsm.last_flags.head_down);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);
}

TEST_CASE(FatigueFSM_Update_StretchReward)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    PoseDescriptor pose = MakePose();

    FsmState state = FSM_NORMAL_WORK;
    FatigueFSM_Update(&fsm, &pose, 16.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 16.0f, 1e-4f);

    pose.stretching = true;
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 1.0f, 1e-4f);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_FALSE(fsm.last_flags.leaning);

    // Reward clamps at zero.
    FatigueFSM fsm2;
    FatigueFSM_Init(&fsm2, 100.0f, 180.0f);
    fsm2.fatigue_score = 5.0f;
    pose.stretching = true;
    FatigueFSM_Update(&fsm2, &pose, 8.0f, &state);
    CHECK_NEAR(fsm2.fatigue_score, 0.0f, 1e-6f);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // Stretching still reports the geometric flags and overrides slouching.
    FatigueFSM fsm3;
    FatigueFSM_Init(&fsm3, 100.0f, 180.0f);
    fsm3.fatigue_score = 20.0f;
    PoseDescriptor lean = MakePose();
    lean.shoulder_width = 0.24f;
    lean.stretching = true;
    FatigueFSM_Update(&fsm3, &lean, 8.0f, &state);
    CHECK_TRUE(fsm3.last_flags.leaning);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm3.fatigue_score, 5.0f, 1e-4f);
}

TEST_CASE(FatigueFSM_Update_StiffnessDetection)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    PoseDescriptor pose = MakePose();
    FsmState state = FSM_NORMAL_WORK;

    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        FatigueFSM_Update(&fsm, &pose, 1.0f, &state);
        if (i + 1 < EG_STIFFNESS_WINDOW) {
            CHECK_FALSE(fsm.last_flags.stiff);
        }
    }
    CHECK_EQ(fsm.ring_count, EG_STIFFNESS_WINDOW);
    CHECK_TRUE(fsm.last_flags.stiff);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);

    // Ring buffer wraps and keeps detecting stiffness.
    for (int i = 0; i < 12; ++i) {
        FatigueFSM_Update(&fsm, &pose, 1.0f, &state);
    }
    CHECK_EQ(fsm.ring_count, EG_STIFFNESS_WINDOW);
    CHECK_TRUE(fsm.last_flags.stiff);
}

TEST_CASE(FatigueFSM_Update_StiffnessRejectsMovement)
{
    FsmState state = FSM_NORMAL_WORK;

    // Center movement above threshold.
    FatigueFSM center;
    FatigueFSM_Init(&center, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.center_x = (i % 2 == 0) ? 0.50f : 0.60f;
        FatigueFSM_Update(&center, &pose, 1.0f, &state);
    }
    CHECK_EQ(center.ring_count, EG_STIFFNESS_WINDOW);
    CHECK_FALSE(center.last_flags.stiff);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // Small center movement (sigma 0.01) is still above the 0.008 threshold.
    FatigueFSM jitter;
    FatigueFSM_Init(&jitter, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.center_x = (i % 2 == 0) ? 0.50f : 0.52f;
        FatigueFSM_Update(&jitter, &pose, 1.0f, &state);
    }
    CHECK_FALSE(jitter.last_flags.stiff);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // Nose movement above threshold while center/shoulders stay still.
    FatigueFSM nose;
    FatigueFSM_Init(&nose, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.nose_x = (i % 2 == 0) ? 0.50f : 0.54f;
        FatigueFSM_Update(&nose, &pose, 1.0f, &state);
    }
    CHECK_FALSE(nose.last_flags.stiff);

    // Shoulder-width movement above threshold (kept below lean threshold).
    FatigueFSM shoulder;
    FatigueFSM_Init(&shoulder, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.shoulder_width = (i % 2 == 0) ? 0.20f : 0.225f;
        FatigueFSM_Update(&shoulder, &pose, 1.0f, &state);
    }
    CHECK_FALSE(shoulder.last_flags.stiff);
    CHECK_FALSE(shoulder.last_flags.leaning);
}

TEST_CASE(FatigueFSM_Update_AwayRecoveryAndReset)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f); // normal +1/s, recovery 1.25/s
    PoseDescriptor pose = MakePose();
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 16.0f, 1e-4f);

    // First missing sample preserves state and does not decay score.
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 1);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 16.0f, 1e-4f);

    // Second consecutive missing sample enters AWAY_RESTING and decays 10 points.
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_EQ(fsm.away_sample_count, 2);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 6.0f, 1e-4f);
    CHECK_EQ(fsm.ring_count, 0);

    // Third sample clamps score at zero and resets away elapsed.
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
}

TEST_CASE(FatigueFSM_Update_AwayProgressSurvivesSinglePresentFlicker)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f); // normal +1/s, recovery 1.25/s
    PoseDescriptor pose = MakePose();
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state); // score 16
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state); // AWAY, elapsed 8, score 6
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 6.0f, 1e-4f);

    // 单帧在位抖动：恢复进度不清零，但不继续衰减。
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_EQ(fsm.present_sample_count, 1);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 14.0f, 1e-4f);

    // 再次离开时在原有恢复进度上继续累计。
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.away_elapsed_sec, 16.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 4.0f, 1e-4f);

    // 连续两帧确认在位后才清空恢复进度。
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_NEAR(fsm.away_elapsed_sec, 16.0f, 1e-4f);
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_EQ(fsm.present_sample_count, 2);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
}

TEST_CASE(FatigueFSM_Update_AwayRestDurationForcesZero)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 16.0f); // recovery 6.25/s
    PoseDescriptor pose = MakePose();
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, &pose, 150.0f, &state); // score 150
    CHECK_NEAR(fsm.fatigue_score, 150.0f, 1e-4f);

    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 150.0f, 1e-4f);

    FatigueFSM_Update(&fsm, &absent, 8.0f, &state); // away_elapsed=8, score=100
    CHECK_NEAR(fsm.fatigue_score, 100.0f, 1e-4f);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);

    FatigueFSM_Update(&fsm, &absent, 8.0f, &state); // away_elapsed=16 >= rest
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
}

TEST_CASE(FatigueFSM_Update_ReappearAndStatePreservation)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);
    PoseDescriptor leaning = MakePose();
    leaning.shoulder_width = 0.24f;
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, &leaning, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);

    // One absent sample keeps SLOUCHING.
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);
    CHECK_EQ(fsm.away_sample_count, 1);

    // Reappearing resets away tracking and resumes accumulation.
    PoseDescriptor normal = MakePose();
    const float before = fsm.fatigue_score;
    FatigueFSM_Update(&fsm, &normal, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.fatigue_score, before + 8.0f, 1e-4f);

    // Two absent samples after that enter AWAY_RESTING.
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
}

TEST_CASE(FatigueFSM_ResetClearsTransientStateButKeepsBaseline)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);
    FatigueFSM_SetBaseline(&fsm, 0.25f, 0.15f);
    PoseDescriptor leaning = MakePose();
    leaning.shoulder_width = 0.30f;
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;
    FatigueFSM_Update(&fsm, &leaning, 8.0f, &state);
    FatigueFSM_Update(&fsm, &leaning, 8.0f, &state);
    CHECK_TRUE(fsm.last_flags.leaning);
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 1);
    CHECK_FALSE(fsm.last_flags.leaning);

    FatigueFSM_Reset(&fsm);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
    CHECK_EQ(fsm.ring_count, 0);
    CHECK_EQ(fsm.ring_head, 0);
    CHECK_EQ((int)fsm.last_state, (int)FSM_NORMAL_WORK);
    CHECK_FALSE(fsm.last_flags.leaning);
    CHECK_FALSE(fsm.last_flags.head_down);
    CHECK_FALSE(fsm.last_flags.stiff);
    CHECK_TRUE(fsm.has_baseline);
    CHECK_NEAR(fsm.base_shoulder_width, 0.25f, 1e-5f);

    FatigueFSM_Reset(nullptr);
}

TEST_CASE(FatigueFSM_TickUnknownBehavior)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    PoseDescriptor leaning = MakePose();
    leaning.shoulder_width = 0.24f;
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, &leaning, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);
    CHECK_TRUE(fsm.last_flags.leaning);
    CHECK_EQ(fsm.ring_count, 1);

    FatigueFSM_TickUnknown(&fsm, 4.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 12.0f, 1e-4f);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);
    CHECK_EQ(fsm.ring_count, 0);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_FALSE(fsm.last_flags.leaning);

    // Invalid arguments leave state untouched.
    FsmState sentinel = FSM_AWAY_RESTING;
    const float scoreBefore = fsm.fatigue_score;
    FatigueFSM_TickUnknown(nullptr, 4.0f, &sentinel);
    CHECK_EQ((int)sentinel, (int)FSM_AWAY_RESTING);
    FatigueFSM_TickUnknown(&fsm, 4.0f, nullptr);
    FatigueFSM_TickUnknown(&fsm, 0.0f, &sentinel);
    CHECK_EQ((int)sentinel, (int)FSM_AWAY_RESTING);
    FatigueFSM_TickUnknown(&fsm, -2.0f, &sentinel);
    CHECK_NEAR(fsm.fatigue_score, scoreBefore, 1e-6f);
}

TEST_CASE(FatigueFSM_Update_StiffnessExactThresholdBoundaries)
{
    FsmState state = FSM_NORMAL_WORK;

    // Alternating 0 / d produces stddev exactly d / 2 in IEEE double arithmetic.
    // These hit the exact-equality boundaries of the three stiffness thresholds
    // (strict '<' means equality is NOT stiff).
    FatigueFSM center;
    FatigueFSM_Init(&center, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.center_x = (i % 2 == 0) ? 0.0f : 0.016f; // sigma == 0.008f
        FatigueFSM_Update(&center, &pose, 1.0f, &state);
    }
    CHECK_FALSE(center.last_flags.stiff);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    FatigueFSM nose;
    FatigueFSM_Init(&nose, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.nose_x = (i % 2 == 0) ? 0.0f : 0.024f; // sigma == 0.012f
        FatigueFSM_Update(&nose, &pose, 1.0f, &state);
    }
    CHECK_FALSE(nose.last_flags.stiff);

    FatigueFSM shoulder;
    FatigueFSM_Init(&shoulder, 100.0f, 180.0f);
    for (int i = 0; i < EG_STIFFNESS_WINDOW; ++i) {
        PoseDescriptor pose = MakePose();
        pose.shoulder_width = (i % 2 == 0) ? 0.0f : 0.020f; // sigma == 0.010f
        FatigueFSM_Update(&shoulder, &pose, 1.0f, &state);
    }
    CHECK_FALSE(shoulder.last_flags.stiff);
}

TEST_CASE(FatigueFSM_Update_HeadDownRatioExactBoundary)
{
    // base_ratio = 0.10 / 0.10 = 1.0; shoulder = 1.0; neck = 0.78
    // -> ratio == HEAD_DOWN_RATIO * base_ratio exactly, strict '<' is false.
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    FatigueFSM_SetBaseline(&fsm, 0.10f, 0.10f);
    PoseDescriptor pose = MakePose();
    pose.shoulder_width = 1.0f;
    pose.neck_dy = 0.78f;
    FsmState state = FSM_NORMAL_WORK;
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_FALSE(fsm.last_flags.head_down);
}

TEST_CASE(FatigueFSM_Update_TinyBaselineAndZeroShoulderGuards)
{
    FsmState state = FSM_AWAY_RESTING;

    // Tiny baseline shoulder width skips the ratio check via the base_w guard.
    FatigueFSM tiny;
    FatigueFSM_Init(&tiny, 100.0f, 180.0f);
    FatigueFSM_SetBaseline(&tiny, 1.0e-5f, 0.12f);
    PoseDescriptor pose = MakePose();
    pose.shoulder_width = 1.0e-5f;
    pose.neck_dy = 0.11f;
    FatigueFSM_Update(&tiny, &pose, 8.0f, &state);
    CHECK_FALSE(tiny.last_flags.leaning);
    CHECK_FALSE(tiny.last_flags.head_down);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // Larger shoulder with a tiny baseline must still skip the ratio branch.
    FatigueFSM tinyWide;
    FatigueFSM_Init(&tinyWide, 100.0f, 180.0f);
    FatigueFSM_SetBaseline(&tinyWide, 1.0e-5f, 0.12f);
    pose = MakePose();
    pose.shoulder_width = 0.20f;
    pose.neck_dy = 0.11f;
    FatigueFSM_Update(&tinyWide, &pose, 8.0f, &state);
    CHECK_FALSE(tinyWide.last_flags.head_down);

    // Boundary base_w == 1.0e-4 must not enter the ratio comparison.
    FatigueFSM edge;
    FatigueFSM_Init(&edge, 100.0f, 180.0f);
    FatigueFSM_SetBaseline(&edge, 1.0e-4f, 0.12f);
    pose = MakePose();
    pose.shoulder_width = 0.20f;
    pose.neck_dy = 0.11f;
    FatigueFSM_Update(&edge, &pose, 8.0f, &state);
    CHECK_FALSE(edge.last_flags.head_down);

    // Absolute neck threshold equality with the ratio guard skipped.
    FatigueFSM absEdge;
    FatigueFSM_Init(&absEdge, 100.0f, 180.0f);
    FatigueFSM_SetBaseline(&absEdge, 1.0e-5f, 0.12f);
    pose = MakePose();
    pose.shoulder_width = 1.0e-5f;
    pose.neck_dy = 0.78f * 0.12f;
    FatigueFSM_Update(&absEdge, &pose, 8.0f, &state);
    CHECK_FALSE(absEdge.last_flags.head_down);

    // Zero shoulder width skips the ratio check via the pose guard.
    FatigueFSM zero;
    FatigueFSM_Init(&zero, 100.0f, 180.0f);
    pose = MakePose();
    pose.shoulder_width = 0.0f;
    pose.neck_dy = 0.11f;
    FatigueFSM_Update(&zero, &pose, 8.0f, &state);
    CHECK_FALSE(zero.last_flags.leaning);
    CHECK_FALSE(zero.last_flags.head_down);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
}

TEST_CASE(FatigueFSM_Update_AwayExactZeroScoreResetsElapsed)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 100.0f); // recovery = 1 point / second
    PoseDescriptor pose = MakePose();
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, &pose, 8.0f, &state); // score 8
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state); // score exactly 0, elapsed 8 < 100
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
}

TEST_CASE(FatigueFSM_ProductionSchedule_Work50MinRest10Min)
{
    CHECK_EQ(EG_WORK_DURATION_SEC, 3000);
    CHECK_EQ(EG_REST_DURATION_SEC, 600);
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, static_cast<float>(EG_WORK_DURATION_SEC),
                    static_cast<float>(EG_REST_DURATION_SEC));
    PoseDescriptor pose = MakePose();
    PoseDescriptor absent = MakePose();
    absent.present = false;
    FsmState state = FSM_NORMAL_WORK;

    // 375 * 8s = 3000s (50 min) at normal sitting with natural micro-movement
    // reaches the reminder threshold (alternating center avoids the stiffness flag).
    for (int i = 0; i < 375; ++i) {
        pose.center_x = (i % 2 == 0) ? 0.50f : 0.52f;
        FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    }
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 100.0f, 0.1f);

    // About 5 min away recovers roughly half of full fatigue.
    for (int i = 0; i < 38; ++i) {
        FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    }
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.fatigue_score, 50.67f, 0.3f);

    // Continuing past 10 min resets to zero.
    for (int i = 0; i < 40; ++i) {
        FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    }
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-4f);
}

TEST_CASE(FatigueFSM_IsPoseUsable_GatesNoise)
{
    PoseDescriptor pose = MakePose();
    CHECK_FALSE(FatigueFSM_IsPoseUsable(nullptr));
    CHECK_TRUE(FatigueFSM_IsPoseUsable(&pose));

    pose = MakePose();
    pose.avg_confidence = 0.34f;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));
    pose.avg_confidence = 0.35f;
    CHECK_TRUE(FatigueFSM_IsPoseUsable(&pose));

    pose = MakePose();
    pose.shoulder_width = 0.05f;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));
    pose.shoulder_width = 0.06f;
    CHECK_TRUE(FatigueFSM_IsPoseUsable(&pose));
    pose.shoulder_width = 0.96f;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));

    pose = MakePose();
    pose.neck_dy = -0.61f;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));
    pose.neck_dy = 0.91f;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));

    pose = MakePose();
    pose.center_x = 1.10f;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));

    pose = MakePose();
    pose.present = false;
    CHECK_FALSE(FatigueFSM_IsPoseUsable(&pose));
}

TEST_CASE(FatigueFSM_ClassifySample_SeparatesUncertainFromAbsent)
{
    CHECK_EQ((int)FatigueFSM_ClassifySample(nullptr, 80.0f), (int)SAMPLE_UNCERTAIN);

    // 正常光照、清晰在位 → 可用。
    PoseDescriptor pose = MakePose();
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f), (int)SAMPLE_OK);

    // P0-1：下半身置信度不参与门控；仅上半身 7 点置信度决定可用性。
    float kp[EG_KEYPOINT_COUNT][3] = {};
    MakeDefaultKeypoints(kp);
    for (int lower = 11; lower < EG_KEYPOINT_COUNT; ++lower) {
        kp[lower][2] = 0.01f; // 髋/膝/踝被桌面遮挡
    }
    PoseDescriptor upper = {};
    FatigueFSM_ComputePose(kp, &upper);
    CHECK_TRUE(upper.avg_confidence > 0.35f);
    CHECK_EQ((int)FatigueFSM_ClassifySample(&upper, 80.0f), (int)SAMPLE_OK);

    // 低置信且无有效人体：在正常光照下作为离开候选。
    pose = MakePose();
    pose.present = false;
    pose.avg_confidence = 0.24f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f), (int)SAMPLE_ABSENT);

    // 近全黑（luma < 10）→ 视觉不可信，不确定，不判离开。
    pose.avg_confidence = 0.05f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 8.0f), (int)SAMPLE_UNCERTAIN);

    // 真实离开场景：置信度 0.12~0.16 接近底噪 → 确认无人，允许离开恢复。
    pose.avg_confidence = 0.14f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f), (int)SAMPLE_ABSENT);
    pose.avg_confidence = 0.16f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 30.0f), (int)SAMPLE_ABSENT);

    // 可用性边界：恰好等于可用门槛时仍判离开候选。
    pose.avg_confidence = 0.20f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f), (int)SAMPLE_ABSENT);
}

TEST_CASE(FatigueFSM_AwayDecaysFatigueAtRealConfidence)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 3000.0f, 600.0f);
    FatigueFSM_SetScore(&fsm, 100.0f);
    FsmState state = FSM_NORMAL_WORK;

    // 复现日志中的离席：置信度 0.12~0.16、present=false、光照正常。
    PoseDescriptor absent = MakePose();
    absent.present = false;
    const float confSequence[] = {0.14f, 0.16f, 0.12f, 0.14f, 0.13f};
    for (float conf : confSequence) {
        absent.avg_confidence = conf;
        CHECK_EQ((int)FatigueFSM_ClassifySample(&absent, 60.0f), (int)SAMPLE_ABSENT);
        (void)FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    }
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    // 5 帧 × 8s = 40s，其中首帧为确认延迟，其余 32s 按 100/600 衰减。
    CHECK_TRUE(fsm.fatigue_score < 100.0f);
    CHECK_NEAR(fsm.fatigue_score, 100.0f - (100.0f / 600.0f) * 32.0f, 0.2f);
}

TEST_CASE(FatigueFSM_UncertainNeverDecaysFatigue)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 3000.0f, 600.0f);
    FatigueFSM_SetScore(&fsm, 80.0f);
    FsmState state = FSM_NORMAL_WORK;

    // 近全黑或几何不可信：连续多帧不积分、不衰减、不切换状态。
    PoseDescriptor lowConf = MakePose();
    lowConf.present = true;
    lowConf.avg_confidence = 0.34f;
    for (int i = 0; i < 20; ++i) {
        CHECK_EQ((int)FatigueFSM_ClassifySample(&lowConf, 60.0f), (int)SAMPLE_UNCERTAIN);
        FatigueFSM_TickUnknown(&fsm, 8.0f, &state);
    }
    CHECK_NEAR(fsm.fatigue_score, 80.0f, 1e-6f);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
}

TEST_CASE(FatigueFSM_ScoreNeverGoesNegative)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    PoseDescriptor pose = MakePose();
    pose.stretching = true;
    FsmState state = FSM_NORMAL_WORK;
    FatigueFSM_Update(&fsm, &pose, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);

    PoseDescriptor absent = MakePose();
    absent.present = false;
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    FatigueFSM_Update(&fsm, &absent, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
}
