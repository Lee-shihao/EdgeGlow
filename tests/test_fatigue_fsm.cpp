#include "test_framework.h"
#include "presence.h"
#include "posture.h"
#include "fatigue_fsm.h"
#include "work_stats.h"
#include "calibration.h"
#include "camera_geometry.h"
#include "reminder_policy.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace {
void points(float kp[17][3],float c=.9f) {
    memset(kp,0,17*3*sizeof(float));
    const int ix[]={0,3,4,5,6,9,10};
    const float ys[]={.30f,.29f,.29f,.55f,.55f,.75f,.75f};
    const float xs[]={.50f,.44f,.56f,.40f,.60f,.30f,.70f};
    for(int i=0;i<7;++i) { kp[ix[i]][0]=ys[i];kp[ix[i]][1]=xs[i];kp[ix[i]][2]=c; }
}
PoseDescriptor pose() {
    float kp[17][3]; points(kp); PoseDescriptor p{};Posture_ComputeDescriptor(kp,&p);return p;
}
void step(FatigueFSM& f,PresenceEvidence e,float dt,WorkStats* stats=nullptr,const PostureFlags* p=nullptr) {
    FsmState state;
    REQUIRE(FatigueFSM_Update(&f,e,p,dt,&state));
    if(stats) WorkStats_OnSample(stats,f.interval_sec,f.interval_presence,Posture_IsPoor(p),
                                FatigueFSM_GetScore(&f),f.load.reminder_fired);
}
void settle(PostureAnalyzer& a,const PoseDescriptor& p,PostureFlags& f) {
    Posture_Analyze(&a,&p,0,&f);
    Posture_Analyze(&a,&p,5,&f);
    Posture_Analyze(&a,&p,5,&f);
}
}
TEST_CASE(Presence_BinaryPresentOrAbsent) {
    float kp[17][3];points(kp);auto r=Presence_Evaluate(kp);
    CHECK_EQ((int)r.evidence,(int)PRESENCE_EVIDENCE_PRESENT);
    CHECK_NEAR(r.confidence,.9f,1e-5f);
    points(kp,.14f);CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
    points(kp,.34f);CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
    points(kp,.36f);CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
    points(kp);kp[5][1]=.46f;kp[6][1]=.54f;  // 塌缩肩宽：几何不合格
    CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_EQ((int)Presence_Evaluate(nullptr).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
}
TEST_CASE(Presence_OcclusionToleratedAndInvalidInputAbsent) {
    float kp[17][3];points(kp);kp[5][2]=0;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_PRESENT);
    points(kp);kp[0][2]=kp[3][2]=kp[4][2]=0;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_PRESENT);
    points(kp);kp[0][0]=std::numeric_limits<float>::quiet_NaN();
    CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
    points(kp);kp[0][1]=-1;
    CHECK_EQ((int)Presence_Evaluate(kp).evidence,(int)PRESENCE_EVIDENCE_ABSENT);
    CHECK_FALSE(Presence_ImageUsable(0));CHECK_FALSE(Presence_ImageUsable(235));
    CHECK_FALSE(Presence_ImageUsable(std::numeric_limits<float>::quiet_NaN()));
    CHECK_TRUE(Presence_ImageUsable(120));
}
TEST_CASE(Posture_RequiredKeypointsAndFiniteValues) {
    auto p=pose();CHECK_TRUE(Posture_IsUsable(&p));CHECK_TRUE(Posture_IsHeadUsable(&p));
    p.nose_confidence=.01f;CHECK_TRUE(Posture_IsUsable(&p));CHECK_FALSE(Posture_IsHeadUsable(&p));
    PostureAnalyzer a;Posture_Init(&a);Posture_SetBaseline(&a,.2f,.25f);
    p.neck_dy=.01f;PostureFlags f{};settle(a,p,f);CHECK_FALSE(f.head_down);
    p=pose();p.left_shoulder_confidence=.1f;CHECK_FALSE(Posture_IsUsable(&p));
    p=pose();p.shoulder_width=std::numeric_limits<float>::quiet_NaN();CHECK_FALSE(Posture_IsUsable(&p));
    CHECK_FALSE(Posture_BaselineValid(.2f,-.1f));
    CHECK_FALSE(Posture_BaselineValid(std::numeric_limits<float>::infinity(),.1f));
}
TEST_CASE(Posture_ScaleInvariantAndRequiresBaselineAndPersistence) {
    auto p=pose();PostureAnalyzer a;Posture_Init(&a);PostureFlags f{};
    p.shoulder_width=.3f;settle(a,p,f);CHECK_FALSE(f.leaning);
    REQUIRE(Posture_SetBaseline(&a,.2f,.25f));
    p=pose();p.shoulder_width*=.75f;p.neck_dy*=.75f;
    settle(a,p,f);CHECK_FALSE(f.leaning);CHECK_FALSE(f.head_down);
    p=pose();p.shoulder_width=.24f;
    Posture_ClearTransient(&a);Posture_Analyze(&a,&p,0,&f);CHECK_FALSE(f.leaning);
    Posture_Analyze(&a,&p,5,&f);CHECK_TRUE(f.leaning);
    p=pose();Posture_Analyze(&a,&p,5,&f);CHECK_TRUE(f.leaning);
    Posture_Analyze(&a,&p,5,&f);CHECK_FALSE(f.leaning);
    p.neck_dy=.15f;settle(a,p,f);CHECK_TRUE(f.head_down);
}
TEST_CASE(Posture_StaticWindowUsesSecondsAcrossSampleRates) {
    const float intervals[]={1,5,15,30};
    for(float dt:intervals) {
        PostureAnalyzer a;Posture_Init(&a);auto p=pose();PostureFlags f{};
        Posture_Analyze(&a,&p,0,&f);
        float time=0;
        while(time+dt<300) {time+=dt;Posture_Analyze(&a,&p,dt,&f);CHECK_FALSE(f.static_posture);}
        Posture_Analyze(&a,&p,dt,&f);CHECK_TRUE(f.static_posture);
        CHECK_FALSE(Posture_IsPoor(&f));
        Posture_Analyze(&a,&p,60,&f);CHECK_FALSE(f.static_posture);
    }
}
TEST_CASE(Posture_MotionAndRecalibrationResetWindow) {
    PostureAnalyzer a;Posture_Init(&a);auto p=pose();PostureFlags f{};
    for(int i=0;i<80;++i) {p.center_x=i%2?.4f:.6f;Posture_Analyze(&a,&p,5,&f);}
    CHECK_FALSE(f.static_posture);
    p=pose();for(int i=0;i<80;++i) Posture_Analyze(&a,&p,5,&f);
    CHECK_TRUE(f.static_posture);Posture_SetBaseline(&a,.2f,.25f);
    CHECK_EQ(a.ring_count,0);CHECK_FALSE(a.last_flags.static_posture);
}
TEST_CASE(Calibration_OneRequestCompletesStableFreshSamples) {
    CalibrationSession c;auto p=pose();float w=0,d=0;c.start(1000);
    for(int i=0;i<4;++i) CHECK_EQ((int)c.update(1000+i*1000,&p,&w,&d),(int)CalibrationSession::Result::Waiting);
    CHECK_EQ((int)c.update(5000,&p,&w,&d),(int)CalibrationSession::Result::Ready);
    CHECK_FALSE(c.active());CHECK_NEAR(w,.2f,1e-5f);CHECK_NEAR(d,.25f,1e-5f);
}
TEST_CASE(Calibration_InvalidUnstableExpiredAndStaleSamples) {
    CalibrationSession c;auto p=pose();float w=0,d=0;c.start(1000);
    c.update(1000,&p,&w,&d);c.update(2000,nullptr,&w,&d);CHECK_EQ(c.progress(),0);
    c.update(3000,&p,&w,&d);p.shoulder_width=.4f;c.update(4000,&p,&w,&d);CHECK_EQ(c.progress(),1);
    c.update(10000,&p,&w,&d);CHECK_EQ(c.progress(),1);
    CHECK_EQ((int)c.update(31000,&p,&w,&d),(int)CalibrationSession::Result::Failed);
    CHECK_FALSE(c.active());
}
TEST_CASE(Fatigue_FirstSampleAndTransitionsDoNotInventTime) {
    FatigueFSM f;FatigueFSM_Init(&f,100,80);WorkStats s{};step(f,PRESENCE_EVIDENCE_PRESENT,0,&s);
    CHECK_EQ((int)f.presence,(int)PRESENCE_ABSENT);CHECK_NEAR(f.load.work_load,0,1e-6f);
    step(f,PRESENCE_EVIDENCE_PRESENT,5,&s);CHECK_NEAR(f.load.work_load,5,1e-6f);
    CHECK_NEAR(s.work_sec,5,1e-6f);
    step(f,PRESENCE_EVIDENCE_ABSENT,5,&s);CHECK_NEAR(f.load.work_load,5,1e-6f);
    CHECK_NEAR(s.work_sec,5,1e-6f);CHECK_NEAR(s.rest_sec,0,1e-6f);
    step(f,PRESENCE_EVIDENCE_ABSENT,3,&s);CHECK_NEAR(f.load.work_load,1.25f,1e-6f);
    CHECK_NEAR(s.rest_sec,3,1e-6f);
}
TEST_CASE(Fatigue_SwitchAndLongGapDoNotInventTimeAndRecovery) {
    FatigueFSM f;FatigueFSM_Init(&f,100,80);FatigueFSM_SetScore(&f,80);
    step(f,PRESENCE_EVIDENCE_ABSENT,0);step(f,PRESENCE_EVIDENCE_ABSENT,5);
    float before=f.load.work_load;
    step(f,PRESENCE_EVIDENCE_PRESENT,5);  // 证据切换帧：不结算，打断确认
    CHECK_NEAR(f.load.work_load,before,1e-5f);
    step(f,PRESENCE_EVIDENCE_ABSENT,5);CHECK_NEAR(f.load.work_load,before,1e-5f);
    step(f,PRESENCE_EVIDENCE_ABSENT,5);CHECK_TRUE(f.load.work_load<before);
    FatigueFSM_InvalidateObservation(&f);before=f.load.work_load;
    step(f,PRESENCE_EVIDENCE_ABSENT,600);CHECK_NEAR(f.load.work_load,before,1e-5f);
}
TEST_CASE(Fatigue_LongGapsDuplicateTimesAndInvalidInput) {
    FatigueFSM f;FatigueFSM_Init(&f,100,80);FsmState state=FSM_UNKNOWN;
    CHECK_FALSE(FatigueFSM_Update(&f,PRESENCE_EVIDENCE_PRESENT,nullptr,-1,&state));
    CHECK_FALSE(FatigueFSM_Update(&f,PRESENCE_EVIDENCE_PRESENT,nullptr,std::numeric_limits<float>::infinity(),&state));
    step(f,PRESENCE_EVIDENCE_PRESENT,0);step(f,PRESENCE_EVIDENCE_PRESENT,0);
    CHECK_NEAR(f.load.work_load,0,1e-6f);step(f,PRESENCE_EVIDENCE_PRESENT,5);
    CHECK_NEAR(f.load.work_load,5,1e-6f);step(f,PRESENCE_EVIDENCE_PRESENT,60);
    CHECK_NEAR(f.load.work_load,5,1e-6f);
}
TEST_CASE(Fatigue_TimeBasedConfirmationPreventsRapidDuplicateEvidence) {
    FatigueFSM f;FatigueFSM_Init(&f,100,80);
    step(f,PRESENCE_EVIDENCE_PRESENT,0);
    step(f,PRESENCE_EVIDENCE_PRESENT,1);step(f,PRESENCE_EVIDENCE_PRESENT,1);
    CHECK_EQ((int)f.presence,(int)PRESENCE_ABSENT);
    step(f,PRESENCE_EVIDENCE_PRESENT,1);CHECK_EQ((int)f.presence,(int)PRESENCE_PRESENT);
}
TEST_CASE(Fatigue_ProductionScheduleAndStatsAcrossAdaptiveRates) {
    FatigueFSM f;FatigueFSM_Init(&f,3000,600);WorkStats s{};
    step(f,PRESENCE_EVIDENCE_PRESENT,0,&s);
    for(int i=0;i<600;++i) step(f,PRESENCE_EVIDENCE_PRESENT,5,&s);
    CHECK_NEAR(f.load.work_load,100,.01);CHECK_NEAR(s.work_sec,3000,.01);
    CHECK_TRUE(f.load.reminder_active);CHECK_EQ(s.reminder_count,1u);
    step(f,PRESENCE_EVIDENCE_ABSENT,5,&s);
    for(int i=0;i<20;++i) step(f,PRESENCE_EVIDENCE_ABSENT,30,&s);
    CHECK_NEAR(f.load.work_load,0,.01);CHECK_NEAR(s.rest_sec,600,.01);
    CHECK_FALSE(f.load.reminder_active);
}
TEST_CASE(Fatigue_CompleteRestClearsOverdueLoad) {
    FatigueFSM f;FatigueFSM_Init(&f,3000,600);FatigueFSM_SetScore(&f,240);
    step(f,PRESENCE_EVIDENCE_ABSENT,0);
    for(int i=0;i<20;++i) step(f,PRESENCE_EVIDENCE_ABSENT,30);
    CHECK_NEAR(f.load.work_load,0,1e-6f);CHECK_FALSE(f.load.reminder_active);
}
TEST_CASE(Fatigue_PostureIsSeparateAndUnavailableDoesNotRecoverIt) {
    FatigueFSM f;FatigueFSM_Init(&f,3000,600);PostureFlags p{true,false,false};
    step(f,PRESENCE_EVIDENCE_PRESENT,0,nullptr,&p);
    step(f,PRESENCE_EVIDENCE_PRESENT,5,nullptr,&p);
    CHECK_EQ((int)f.last_state,(int)FSM_SLOUCHING);
    const float posture=f.load.posture_load;step(f,PRESENCE_EVIDENCE_PRESENT,5);
    CHECK_NEAR(f.load.posture_load,posture,1e-6f);
    p={false,false,true};step(f,PRESENCE_EVIDENCE_PRESENT,5,nullptr,&p);
    CHECK_EQ((int)f.last_state,(int)FSM_LOW_ACTIVITY);CHECK_FALSE(Posture_IsPoor(&p));
}
TEST_CASE(CameraGeometry_IsotropicAndPaddingCannotBecomeAValidPoint) {
    CaptureTransform t{};t.src_width=1920;t.src_height=1080;
    t.content_width=192;t.content_height=108;t.content_y=42;
    float kp[17][3];points(kp);kp[0][0]=.1f;
    CHECK_FALSE(Camera_NormalizeKeypoints(kp,t));CHECK_NEAR(kp[0][2],0,1e-6f);
    points(kp);kp[5][0]=.5f;kp[6][0]=.6f;
    CHECK_TRUE(Camera_NormalizeKeypoints(kp,t));
    CHECK_NEAR(kp[6][0]-kp[5][0],.1f,1e-5f);
}
TEST_CASE(PostureReminder_PersistenceCooldownAndUnknownReset) {
    PostureReminder r;PostureFlags f{true,false,false};
    for(int i=1;i<6;++i) CHECK_FALSE(r.update(i*5000,5,true,f));
    CHECK_TRUE(r.update(30000,5,true,f));CHECK_FALSE(r.update(35000,5,true,f));
    CHECK_FALSE(r.update(40000,5,false,f));r.reset();
    for(int i=0;i<5;++i) CHECK_FALSE(r.update(i*5000,5,true,f));
    CHECK_FALSE(r.update(30000,5,false,f));
    CHECK_FALSE(r.update(35000,5,true,f));
}

TEST_CASE(Fatigue_SetDurationsUpdatesRate) {
    FatigueFSM f;FatigueFSM_Init(&f,3000,600);
    step(f,PRESENCE_EVIDENCE_PRESENT,0);
    step(f,PRESENCE_EVIDENCE_PRESENT,5);
    // 调整为测试节律后，后续结算区间按新工作日长计算速率（100/100*5=5）。
    FatigueFSM_SetDurations(&f,100,50);
    CHECK_NEAR(f.work_duration_sec,100,1e-4f);
    CHECK_NEAR(f.rest_duration_sec,50,1e-4f);
    const double before=f.load.work_load;
    step(f,PRESENCE_EVIDENCE_PRESENT,5);
    CHECK_NEAR((float)(f.load.work_load-before),5.0f,1e-4f);
    // 非法值保持原值。
    FatigueFSM_SetDurations(&f,-1,0);
    CHECK_NEAR(f.work_duration_sec,100,1e-4f);
    CHECK_NEAR(f.rest_duration_sec,50,1e-4f);
    FatigueFSM_SetDurations(nullptr,100,50);
}
