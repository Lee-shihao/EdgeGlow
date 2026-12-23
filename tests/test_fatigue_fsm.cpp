#include "test_framework.h"

#include "fatigue_fsm.h"
#include "posture.h"
#include "presence.h"

#include <cmath>
#include <cstring>

namespace {

void SetKeypoint(float kp[EG_KEYPOINT_COUNT][3], int index, float y, float x, float score)
{
    kp[index][0] = y;
    kp[index][1] = x;
    kp[index][2] = score;
}

// 默认坐姿：鼻尖/耳朵/双肩/双腕都在合理位置且高置信。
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
    return pose;
}

} // namespace

// ============================================================================
// PresenceDetector
// ============================================================================

TEST_CASE(Presence_NormalSittingPresent)
{
    float kp[EG_KEYPOINT_COUNT][3];
    MakeDefaultKeypoints(kp);

    const PresenceResult r = Presence_Evaluate(kp);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_PRESENT);
    CHECK_TRUE(r.geometry_ok);
    // 头肩评分：H=0.9, S=0.9 -> P=0.9。
    CHECK_NEAR(r.confidence, 0.90f, 1e-4f);
}

TEST_CASE(Presence_HeadShoulderScoringFormula)
{
    // 验证 H/S/P 公式：仅头部强（低头/肩部被遮挡）与仅肩部强（头部低置信）。
    float kp[EG_KEYPOINT_COUNT][3];

    // 仅头部可见（头 3 点 > 0.35，肩部低置信）：H=0.50, S=0.05 -> P=0.2525 -> 中间区间。
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.50f;
    kp[3][2] = 0.40f;
    kp[4][2] = 0.40f;
    kp[5][2] = 0.05f;
    kp[6][2] = 0.05f;
    PresenceResult r = Presence_Evaluate(kp);
    CHECK_NEAR(r.confidence, 0.45f * 0.50f + 0.55f * 0.05f, 1e-4f);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_NONE);
    CHECK_TRUE(r.geometry_ok);

    // 头部全部低置信但双肩强：H=0.10, S=0.9 -> P=0.54 >= 0.38 -> PRESENT。
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.10f;
    kp[3][2] = 0.10f;
    kp[4][2] = 0.10f;
    r = Presence_Evaluate(kp);
    CHECK_NEAR(r.confidence, 0.45f * 0.10f + 0.55f * 0.90f, 1e-4f);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_PRESENT);

    // 单肩缺失：S = 0.6*max + 0.4*min。
    MakeDefaultKeypoints(kp);
    kp[5][2] = 0.05f;   // 左肩缺失
    kp[6][2] = 0.90f;   // 右肩强
    kp[0][2] = 0.90f;
    kp[3][2] = 0.80f;
    kp[4][2] = 0.80f;
    r = Presence_Evaluate(kp);
    const float expectS = 0.6f * 0.90f + 0.4f * 0.05f;
    CHECK_NEAR(r.confidence, 0.45f * 0.90f + 0.55f * expectS, 1e-4f);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_PRESENT);
}

TEST_CASE(Presence_NullKeypointsIsAbsentEvidence)
{
    const PresenceResult r = Presence_Evaluate(nullptr);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_FALSE(r.geometry_ok);
}

TEST_CASE(Presence_TrueAbsentIsAbsentEvidence)
{
    float kp[EG_KEYPOINT_COUNT][3] = {};
    // 所有关键点置信度接近底噪（如日志中的真实离席 0.12~0.16）。
    const float confSequence[] = {0.14f, 0.16f, 0.12f, 0.14f, 0.13f};
    for (float conf : confSequence) {
        for (int i = 0; i < EG_KEYPOINT_COUNT; ++i) {
            kp[i][2] = conf;
        }
        CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_ABSENT);
    }
}

TEST_CASE(Presence_CollapsedGhostKeypointsIsAbsentEvidence)
{
    // 实测空椅上的“幻觉关键点”：置信度 0.29~0.49 超过存在阈值，
    // 但位置全部塌缩到同一点（肩宽 ~0.006，离散度 ~0）。不构成在位证据。
    float kp[EG_KEYPOINT_COUNT][3];
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 0, 0.500f, 0.500f, 0.39f);
    SetKeypoint(kp, 3, 0.500f, 0.500f, 0.47f);
    SetKeypoint(kp, 4, 0.500f, 0.500f, 0.49f);
    SetKeypoint(kp, 5, 0.503f, 0.500f, 0.37f);
    SetKeypoint(kp, 6, 0.503f, 0.500f, 0.32f);
    PresenceResult r = Presence_Evaluate(kp);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_FALSE(r.geometry_ok);

    // 肩宽过小（< EG_PRESENCE_MIN_SHOULDER_WIDTH）同样不构成人体证据
    MakeDefaultKeypoints(kp);
    SetKeypoint(kp, 5, 0.55f, 0.49f, 0.90f);
    SetKeypoint(kp, 6, 0.55f, 0.51f, 0.90f);
    r = Presence_Evaluate(kp);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_FALSE(r.geometry_ok);
}

TEST_CASE(Presence_BackgroundHallucinationSinglePointIsAbsentEvidence)
{
    // 实测遮挡/空椅样本：头肩 5 点中最多 1 点超过 0.35 -> 几何不合格。
    float kp[EG_KEYPOINT_COUNT][3] = {};
    SetKeypoint(kp, 0, 0.14f, 0.33f, 0.30f);
    SetKeypoint(kp, 3, 0.11f, 0.24f, 0.28f);
    SetKeypoint(kp, 4, 0.08f, 0.50f, 0.46f);   // 唯一超过 0.35 的点
    SetKeypoint(kp, 5, 0.52f, 0.20f, 0.18f);
    SetKeypoint(kp, 6, 0.33f, 0.70f, 0.16f);
    const PresenceResult r = Presence_Evaluate(kp);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_FALSE(r.geometry_ok);
}

TEST_CASE(Presence_OneSidedOcclusionNotAbsent)
{
    float kp[EG_KEYPOINT_COUNT][3];

    // 一侧肩部完全缺失：仍有另一侧肩部与头部证据 -> PRESENT 证据。
    MakeDefaultKeypoints(kp);
    kp[5][2] = 0.05f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_PRESENT);

    MakeDefaultKeypoints(kp);
    kp[6][2] = 0.05f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_PRESENT);

    // 只有肩部证据、头部全低（如低头看键盘）：仍为 PRESENT 证据。
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.05f;
    kp[3][2] = 0.05f;
    kp[4][2] = 0.05f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_PRESENT);

    // 只有头部证据、双肩缺失或低置信：P=0.405 -> PRESENT 证据。
    MakeDefaultKeypoints(kp);
    kp[5][2] = 0.05f;
    kp[6][2] = 0.05f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_PRESENT);
}

TEST_CASE(Presence_WristDoesNotDecidePresence)
{
    float kp[EG_KEYPOINT_COUNT][3];

    // 手腕置信度极高但头部/肩部全缺失：不把手腕当作人体存在的主要证据。
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.05f;
    kp[3][2] = 0.05f;
    kp[4][2] = 0.05f;
    kp[5][2] = 0.05f;
    kp[6][2] = 0.05f;
    kp[9][2] = 0.95f;
    kp[10][2] = 0.95f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_ABSENT);

    // 手腕全低不影响人体存在证据。
    MakeDefaultKeypoints(kp);
    kp[9][2] = 0.0f;
    kp[10][2] = 0.0f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_PRESENT);
}

TEST_CASE(Presence_MiddleBandEvidenceIsNone)
{
    // 中间区间：0.15 < P < 0.38 -> 无明确证据，交由状态机保持原状态。
    float kp[EG_KEYPOINT_COUNT][3];
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.40f;   // H = 0.40
    kp[3][2] = 0.36f;
    kp[4][2] = 0.36f;
    kp[5][2] = 0.36f;   // S = 0.36
    kp[6][2] = 0.36f;
    const PresenceResult r = Presence_Evaluate(kp);
    // P = 0.45*0.40 + 0.55*0.36 = 0.378 -> 略低于 0.38，落在中间区间。
    CHECK_TRUE(r.confidence > EG_PRESENCE_ABSENT_THRESHOLD);
    CHECK_TRUE(r.confidence < EG_PRESENCE_PRESENT_THRESHOLD);
    CHECK_EQ((int)r.evidence, (int)PRESENCE_EVIDENCE_NONE);
    CHECK_TRUE(r.geometry_ok);
}

TEST_CASE(Presence_HeadDownStillPresent)
{
    float kp[EG_KEYPOINT_COUNT][3];

    // 低头姿态变化导致头部置信度降低，但肩部证据仍在 -> PRESENT 证据。
    MakeDefaultKeypoints(kp);
    kp[0][2] = 0.10f;
    kp[3][2] = 0.10f;
    kp[4][2] = 0.10f;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence, (int)PRESENCE_EVIDENCE_PRESENT);
}

// ============================================================================
// PostureAnalyzer
// ============================================================================

TEST_CASE(Posture_ComputeDescriptor)
{
    float kp[EG_KEYPOINT_COUNT][3];
    MakeDefaultKeypoints(kp);

    PoseDescriptor pose = {};
    Posture_ComputeDescriptor(kp, &pose);

    CHECK_NEAR(pose.shoulder_width, 0.20f, 1e-5f);
    CHECK_NEAR(pose.neck_dy, 0.25f, 1e-5f);
    CHECK_NEAR(pose.center_x, 0.50f, 1e-5f);
    CHECK_NEAR(pose.center_y, 0.55f, 1e-5f);
    CHECK_NEAR(pose.nose_x, 0.50f, 1e-5f);
    CHECK_NEAR(pose.nose_y, 0.30f, 1e-5f);
    CHECK_NEAR(pose.avg_confidence, 5.7f / 7.0f, 1e-5f);

    // null 参数安全。
    Posture_ComputeDescriptor(nullptr, nullptr);
    Posture_ComputeDescriptor(kp, nullptr);
    Posture_ComputeDescriptor(nullptr, &pose);
}

TEST_CASE(Posture_UsableGatesNoise)
{
    PoseDescriptor pose = MakePose();
    CHECK_FALSE(Posture_IsUsable(nullptr));
    CHECK_TRUE(Posture_IsUsable(&pose));

    pose = MakePose();
    pose.avg_confidence = 0.34f;
    CHECK_FALSE(Posture_IsUsable(&pose));
    pose.avg_confidence = 0.35f;
    CHECK_TRUE(Posture_IsUsable(&pose));

    pose = MakePose();
    pose.shoulder_width = 0.05f;
    CHECK_FALSE(Posture_IsUsable(&pose));
    pose.shoulder_width = 0.06f;
    CHECK_TRUE(Posture_IsUsable(&pose));
    pose.shoulder_width = 0.96f;
    CHECK_FALSE(Posture_IsUsable(&pose));

    pose = MakePose();
    pose.neck_dy = -0.61f;
    CHECK_FALSE(Posture_IsUsable(&pose));
    pose.neck_dy = 0.91f;
    CHECK_FALSE(Posture_IsUsable(&pose));

    pose = MakePose();
    pose.center_x = 1.10f;
    CHECK_FALSE(Posture_IsUsable(&pose));
}

TEST_CASE(Posture_LeaningAndHeadDown)
{
    PostureAnalyzer analyzer;
    Posture_Init(&analyzer);
    PostureFlags flags = {};

    // 0.22 < 1.15 * 0.20 不算前倾；0.24 > 0.23 前倾。
    PoseDescriptor pose = MakePose();
    pose.shoulder_width = 0.22f;
    Posture_Analyze(&analyzer, &pose, &flags);
    CHECK_FALSE(flags.leaning);

    pose.shoulder_width = 0.24f;
    Posture_Analyze(&analyzer, &pose, &flags);
    CHECK_TRUE(flags.leaning);

    // 低头：颈距低于 0.78 * 基准。
    PostureAnalyzer down;
    Posture_Init(&down);
    Posture_SetBaseline(&down, 0.20f, 0.12f);
    PoseDescriptor headDown = MakePose();
    headDown.neck_dy = 0.09f;
    Posture_Analyze(&down, &headDown, &flags);
    CHECK_TRUE(flags.head_down);
    CHECK_FALSE(flags.leaning);

    headDown.neck_dy = 0.11f;
    Posture_Analyze(&down, &headDown, &flags);
    CHECK_FALSE(flags.head_down);
}

TEST_CASE(Posture_StaticPostureDetectedAfterWindow)
{
    PostureAnalyzer analyzer;
    Posture_Init(&analyzer);
    PostureFlags flags = {};
    PoseDescriptor still = MakePose();

    for (int i = 0; i < EG_STATIC_WINDOW; ++i) {
        Posture_Analyze(&analyzer, &still, &flags);
        if (i + 1 < EG_STATIC_WINDOW) {
            CHECK_FALSE(flags.static_posture);
        }
    }
    CHECK_EQ(analyzer.ring_count, EG_STATIC_WINDOW);
    CHECK_TRUE(flags.static_posture);

    // 移动超过阈值则不判静态姿态。
    PostureAnalyzer moving;
    Posture_Init(&moving);
    for (int i = 0; i < EG_STATIC_WINDOW; ++i) {
        PoseDescriptor p = MakePose();
        p.center_x = (i % 2 == 0) ? 0.50f : 0.60f;
        Posture_Analyze(&moving, &p, &flags);
    }
    CHECK_FALSE(flags.static_posture);

    // 清空瞬时状态后重新累计，保留校准基准。
    Posture_SetBaseline(&analyzer, 0.25f, 0.15f);
    Posture_ClearTransient(&analyzer);
    CHECK_EQ(analyzer.ring_count, 0);
    CHECK_FALSE(analyzer.last_flags.leaning);
    CHECK_TRUE(analyzer.has_baseline);
    CHECK_NEAR(analyzer.base_shoulder_width, 0.25f, 1e-5f);
}

// ============================================================================
// WorkLoadEngine / FatigueFSM
// ============================================================================

TEST_CASE(FatigueFSM_Init_DefaultsAndValidation)
{
    FatigueFSM fsm = {};
    FatigueFSM_Init(&fsm, 0.0f, 0.0f);
    CHECK_NEAR(fsm.work_duration_sec, 3000.0f, 1e-4f);
    CHECK_NEAR(fsm.rest_duration_sec, 600.0f, 1e-4f);
    CHECK_EQ((int)fsm.last_state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_FALSE(fsm.load.reminder_active);

    FatigueFSM custom = {};
    FatigueFSM_Init(&custom, 100.0f, 50.0f);
    CHECK_NEAR(custom.work_duration_sec, 100.0f, 1e-5f);
    CHECK_NEAR(custom.rest_duration_sec, 50.0f, 1e-5f);

    // 恰好 1.0 不大于阈值，回退默认节律。
    FatigueFSM boundary = {};
    FatigueFSM_Init(&boundary, 1.0f, 1.0f);
    CHECK_NEAR(boundary.work_duration_sec, 3000.0f, 1e-4f);

    FatigueFSM_Init(nullptr, 100.0f, 50.0f);
}

TEST_CASE(FatigueFSM_Update_InvalidArguments)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 180.0f);
    FsmState state = FSM_AWAY_RESTING;
    const float before = fsm.fatigue_score;

    CHECK_FALSE(FatigueFSM_Update(nullptr, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state));
    CHECK_FALSE(FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, nullptr));
    CHECK_FALSE(FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 0.0f, &state));
    CHECK_FALSE(FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, -1.0f, &state));
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.fatigue_score, before, 1e-6f);
}

TEST_CASE(FatigueFSM_PresentGrowsRegardlessOfPosture)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 3000.0f, 600.0f);
    FsmState state = FSM_NORMAL_WORK;

    // 50 分钟末帧正好达到 100：该帧触发提醒，后续帧不再重复触发。
    for (int i = 0; i < 375; ++i) {
        CHECK_TRUE(FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state));
        if (i + 1 < 375) {
            CHECK_FALSE(fsm.load.reminder_fired);
        }
    }
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 100.0f, 0.1f);
    CHECK_TRUE(fsm.load.reminder_active);
    CHECK_TRUE(fsm.load.reminder_fired);
}

TEST_CASE(FatigueFSM_PresentWithUnavailablePostureStillGrows)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 3000.0f, 600.0f);
    FsmState state = FSM_NORMAL_WORK;

    // 姿态不可用（posture == NULL）：基础工作负荷仍按 PRESENT 增长，状态保持正常。
    for (int i = 0; i < 10; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    }
    CHECK_NEAR(fsm.fatigue_score, 80.0f / 30.0f, 1e-3f);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.load.posture_load, 0.0f, 1e-6f);
}

TEST_CASE(FatigueFSM_PoorPostureMarksStateAndSeparateLoad)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 3000.0f, 600.0f);
    FsmState state = FSM_NORMAL_WORK;
    PostureFlags leaning = {true, false, false};

    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, &leaning, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_SLOUCHING);
    CHECK_TRUE(fsm.last_flags.leaning);
    // 基础负荷增长速率不变；姿态负荷独立增长。
    CHECK_NEAR(fsm.fatigue_score, 100.0f / 3000.0f * 8.0f, 1e-5f);
    CHECK_TRUE(fsm.load.posture_load > 0.0f);

    PostureFlags normal = {};
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, &normal, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_FALSE(fsm.last_flags.leaning);
}

TEST_CASE(FatigueFSM_AwayRecoveryRequiresTwoAbsentSamples)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);  // 工作 +1/s，恢复 1.25/s
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 16.0f, 1e-4f);

    // 第一帧 ABSENT：只计数，不恢复、不切换状态。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 1);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 16.0f, 1e-4f);

    // 第二帧 ABSENT：进入恢复并按恢复速率下降。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 6.0f, 1e-4f);

    // 继续离席到零：负荷清零；恢复进度保留到确认返回。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.away_elapsed_sec, 16.0f, 1e-4f);
}

TEST_CASE(FatigueFSM_AwayProgressSurvivesSinglePresentFlicker)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);  // 工作 +1/s，恢复 1.25/s
    FsmState state = FSM_NORMAL_WORK;

    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);  // 16
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);   // AWAY: 6, elapsed 8
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 6.0f, 1e-4f);

    // 单帧在位抖动：暂停恢复、不清空恢复进度、不计入工作。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    CHECK_EQ(fsm.present_sample_count, 1);
    CHECK_NEAR(fsm.away_elapsed_sec, 8.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 6.0f, 1e-4f);
    CHECK_TRUE(state != FSM_AWAY_RESTING);

    // 再次离开：重新确认后回到恢复态，在原有恢复进度上继续累计。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.away_elapsed_sec, 16.0f, 1e-4f);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-4f);

    // 连续两帧确认在位：清空恢复进度并恢复工作累计。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    CHECK_EQ(fsm.present_sample_count, 2);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_TRUE(fsm.fatigue_score > 0.0f);
}

TEST_CASE(FatigueFSM_MiddleBandEvidenceHoldsStateAndClearsCounters)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);  // 工作 +1/s，恢复 1.25/s
    FsmState state = FSM_NORMAL_WORK;

    // 连续 2 次在位证据 -> 确认在位。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    CHECK_EQ((int)FatigueFSM_GetPresence(&fsm), (int)PRESENCE_PRESENT);

    // 单次不在位证据：计数 1，状态不变。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 1);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // 中间区间证据：清零切换计数、保持原状态（仍为在位并继续累计工作负荷）。
    const float before = fsm.fatigue_score;
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_NONE, nullptr, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_EQ(fsm.present_sample_count, 0);
    CHECK_EQ((int)FatigueFSM_GetPresence(&fsm), (int)PRESENCE_PRESENT);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, before + 100.0f / 100.0f * 8.0f, 1e-4f);

    // 中间区间后：单次不在位证据不足以确认离席。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_NONE, nullptr, 8.0f, &state);
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_EQ(fsm.away_sample_count, 1);
    CHECK_EQ((int)FatigueFSM_GetPresence(&fsm), (int)PRESENCE_PRESENT);
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);

    // 连续第 2 次不在位证据 -> 确认离席并进入恢复。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    CHECK_EQ((int)FatigueFSM_GetPresence(&fsm), (int)PRESENCE_ABSENT);
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
}

TEST_CASE(FatigueFSM_ReminderHysteresis)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);  // 工作 +1/s，恢复 1.25/s
    FsmState state = FSM_NORMAL_WORK;

    // 99 不触发。
    fsm.fatigue_score = 99.0f;
    fsm.load.work_load = 99.0f;
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 0.5f, &state);
    CHECK_FALSE(fsm.load.reminder_active);
    CHECK_FALSE(fsm.load.reminder_fired);

    // 跨过 100：触发一次。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 1.0f, &state);
    CHECK_TRUE(fsm.load.reminder_active);
    CHECK_TRUE(fsm.load.reminder_fired);

    // 持续超过 100 不重复触发。
    FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 1.0f, &state);
    CHECK_TRUE(fsm.load.reminder_active);
    CHECK_FALSE(fsm.load.reminder_fired);

    // 下降到 60 以上仍保持提醒（迟滞）：把负荷降到 60~100 区间内验证。
    for (int i = 0; i < 30 && fsm.fatigue_score > 68.0f; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    }
    CHECK_TRUE(fsm.fatigue_score > 60.0f);
    CHECK_TRUE(fsm.fatigue_score < 100.0f);
    CHECK_TRUE(fsm.load.reminder_active);

    // 降到 60 以下解除提醒。
    for (int i = 0; i < 10 && fsm.fatigue_score > 55.0f; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    }
    CHECK_FALSE(fsm.load.reminder_active);

    // 再次达到 100 允许新一轮提醒。
    bool firedAgain = false;
    for (int i = 0; i < 30 && fsm.fatigue_score < 121.0f; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
        if (fsm.load.reminder_fired) {
            firedAgain = true;
            CHECK_TRUE(fsm.fatigue_score >= 100.0f);
        }
    }
    CHECK_TRUE(firedAgain);
    CHECK_TRUE(fsm.load.reminder_active);
}

TEST_CASE(FatigueFSM_ProductionSchedule_Work50MinRest10Min)
{
    CHECK_EQ(EG_WORK_DURATION_SEC, 3000);
    CHECK_EQ(EG_REST_DURATION_SEC, 600);
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, static_cast<float>(EG_WORK_DURATION_SEC),
                    static_cast<float>(EG_REST_DURATION_SEC));
    FsmState state = FSM_NORMAL_WORK;

    // 375 * 8s = 3000s（50 分钟）达到提醒阈值。
    for (int i = 0; i < 375; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_PRESENT, nullptr, 8.0f, &state);
    }
    CHECK_EQ((int)state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.fatigue_score, 100.0f, 0.1f);
    CHECK_TRUE(fsm.load.reminder_active);

    // 离席约 5 分钟恢复约一半。
    for (int i = 0; i < 38; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    }
    CHECK_EQ((int)state, (int)FSM_AWAY_RESTING);
    CHECK_NEAR(fsm.fatigue_score, 50.67f, 0.3f);

    // 继续超过 10 分钟恢复到 0。
    for (int i = 0; i < 40; ++i) {
        FatigueFSM_Update(&fsm, PRESENCE_EVIDENCE_ABSENT, nullptr, 8.0f, &state);
    }
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-4f);
    CHECK_FALSE(fsm.load.reminder_active);
}

TEST_CASE(FatigueFSM_ResetClearsTransientStateButKeepsDuration)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 100.0f, 80.0f);
    fsm.fatigue_score = 55.0f;
    fsm.load.work_load = 55.0f;
    fsm.load.posture_load = 12.0f;
    fsm.load.reminder_active = true;
    fsm.away_sample_count = 1;
    fsm.away_elapsed_sec = 24.0f;
    fsm.last_state = FSM_AWAY_RESTING;

    FatigueFSM_Reset(&fsm);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.load.work_load, 0.0f, 1e-6f);
    CHECK_NEAR(fsm.load.posture_load, 0.0f, 1e-6f);
    CHECK_FALSE(fsm.load.reminder_active);
    CHECK_EQ(fsm.away_sample_count, 0);
    CHECK_EQ(fsm.present_sample_count, 0);
    CHECK_NEAR(fsm.away_elapsed_sec, 0.0f, 1e-6f);
    CHECK_EQ((int)fsm.last_state, (int)FSM_NORMAL_WORK);
    CHECK_NEAR(fsm.work_duration_sec, 100.0f, 1e-5f);
    CHECK_NEAR(fsm.rest_duration_sec, 80.0f, 1e-5f);

    FatigueFSM_Reset(nullptr);
}

TEST_CASE(FatigueFSM_SetScoreSyncsWorkLoadAndReminder)
{
    FatigueFSM fsm;
    FatigueFSM_Init(&fsm, 3000.0f, 600.0f);
    FatigueFSM_SetScore(&fsm, 120.0f);
    CHECK_NEAR(fsm.fatigue_score, 120.0f, 1e-5f);
    CHECK_NEAR(fsm.load.work_load, 120.0f, 1e-5f);
    CHECK_TRUE(fsm.load.reminder_active);
    CHECK_FALSE(fsm.load.reminder_fired);

    FatigueFSM_SetScore(&fsm, -5.0f);
    CHECK_NEAR(fsm.fatigue_score, 0.0f, 1e-6f);
    CHECK_FALSE(fsm.load.reminder_active);

    CHECK_NEAR(FatigueFSM_GetScore(nullptr), 0.0f, 1e-6f);
    CHECK_TRUE(FatigueFSM_GetLoad(nullptr) == nullptr);
    CHECK_TRUE(FatigueFSM_GetLoad(&fsm) == &fsm.load);
}

TEST_CASE(FatigueFSM_ClassifySample_CompatibilityAdapter)
{
    PoseDescriptor pose = MakePose();
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f).evidence, (int)PRESENCE_EVIDENCE_PRESENT);

    pose = MakePose();
    pose.avg_confidence = 0.20f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f).evidence, (int)PRESENCE_EVIDENCE_ABSENT);

    // 几何不可信且平均置信度低于底噪：无人候选，而不是姿态可用。
    pose = MakePose();
    pose.avg_confidence = 0.30f;
    pose.shoulder_width = 0.01f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f).evidence, (int)PRESENCE_EVIDENCE_ABSENT);

    // 姿态几何不可信（肩宽过小）：不视为在位 -> ABSENT。
    pose = MakePose();
    pose.shoulder_width = 0.01f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 80.0f).evidence, (int)PRESENCE_EVIDENCE_ABSENT);

    pose = MakePose();
    pose.avg_confidence = 0.05f;
    CHECK_EQ((int)FatigueFSM_ClassifySample(&pose, 8.0f).evidence, (int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_EQ((int)FatigueFSM_ClassifySample(nullptr, 80.0f).evidence, (int)PRESENCE_EVIDENCE_ABSENT);
}
