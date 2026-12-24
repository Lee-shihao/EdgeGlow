#include "posture.h"
#include <math.h>
#include <string.h>

static bool finite_geometry(const PoseDescriptor* p)
{
    return p && isfinite(p->shoulder_width) && isfinite(p->neck_dy) &&
           isfinite(p->center_x) && isfinite(p->center_y) &&
           isfinite(p->nose_x) && isfinite(p->nose_y);
}
void Posture_ComputeDescriptor(const float kp[EG_KEYPOINT_COUNT][3], PoseDescriptor* out)
{
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!kp) return;
    const float dx = kp[5][1]-kp[6][1], dy = kp[5][0]-kp[6][0];
    out->shoulder_width = sqrtf(dx*dx + dy*dy);
    out->center_x = (kp[5][1]+kp[6][1])*0.5f;
    out->center_y = (kp[5][0]+kp[6][0])*0.5f;
    out->nose_x = kp[0][1]; out->nose_y = kp[0][0];
    out->neck_dy = out->center_y-out->nose_y;
    out->nose_confidence = kp[0][2];
    out->left_shoulder_confidence = kp[5][2];
    out->right_shoulder_confidence = kp[6][2];
    const int indices[] = {0,3,4,5,6,9,10};
    for (int i=0;i<7;++i) out->avg_confidence += kp[indices[i]][2]/7.0f;
}
static bool valid_conf(float c) { return isfinite(c) && c >= EG_POSE_USABLE_CONF && c <= 1.0f; }
bool Posture_IsUsable(const PoseDescriptor* p)
{
    return finite_geometry(p) && valid_conf(p->left_shoulder_confidence) &&
           valid_conf(p->right_shoulder_confidence) &&
           p->shoulder_width >= 0.06f && p->shoulder_width <= 0.95f &&
           p->center_x >= 0.0f && p->center_x <= 1.0f &&
           p->center_y >= 0.0f && p->center_y <= 1.0f;
}
bool Posture_IsHeadUsable(const PoseDescriptor* p)
{
    return Posture_IsUsable(p) && valid_conf(p->nose_confidence) &&
           p->nose_x >= 0.0f && p->nose_x <= 1.0f &&
           p->nose_y >= 0.0f && p->nose_y <= 1.0f &&
           p->neck_dy >= -0.15f && p->neck_dy <= 0.60f;
}
bool Posture_BaselineValid(float w, float d)
{
    return isfinite(w) && isfinite(d) && w >= 0.06f && w <= 0.95f &&
           d >= 0.02f && d <= 0.60f && d/w >= 0.10f && d/w <= 3.0f;
}
void Posture_Init(PostureAnalyzer* a) { if (a) memset(a, 0, sizeof(*a)); }
void Posture_ClearTransient(PostureAnalyzer* a)
{
    if (!a) return;
    a->ring_head=a->ring_count=0;
    a->has_previous=false;
    memset(&a->last_flags,0,sizeof(a->last_flags));
    memset(&a->leaning,0,sizeof(a->leaning));
    memset(&a->head_down,0,sizeof(a->head_down));
}
void Posture_Reset(PostureAnalyzer* a) { Posture_ClearTransient(a); }
bool Posture_SetBaseline(PostureAnalyzer* a, float w, float d)
{
    if (!a || !Posture_BaselineValid(w,d)) return false;
    Posture_ClearTransient(a);
    a->base_shoulder_width=w; a->base_neck_dy=d; a->has_baseline=true;
    return true;
}
static bool latch(PostureLatch* l, bool enter, bool stay, float dt)
{
    const bool desired=l->active ? stay : enter;
    if (desired != l->candidate) { l->candidate=desired; l->elapsed=0.0f; }
    else l->elapsed += dt;
    const float required=desired ? 5.0f : 3.0f;
    if (l->candidate != l->active && l->elapsed >= required) l->active=l->candidate;
    return l->active;
}
static bool is_static(const PostureAnalyzer* a)
{
    // 按时间从最新向前取恰好五分钟，避免样本数随采样频率改变含义。
    double remaining=EG_STATIC_DURATION_SEC, weight=0.0, sum[5]={0}, sq[5]={0};
    for (int j=0;j<a->ring_count && remaining>0.0001;++j) {
        const int i=(a->ring_head-1-j+EG_STATIC_WINDOW)%EG_STATIC_WINDOW;
        const double dt=fmin(a->ring_dt[i],remaining);
        const double v[5]={a->ring_x[i],a->ring_y[i],a->ring_nose_x[i],a->ring_nose_y[i],a->ring_shoulder_w[i]};
        for(int k=0;k<5;++k) { sum[k]+=v[k]*dt; sq[k]+=v[k]*v[k]*dt; }
        weight+=dt; remaining-=dt;
    }
    if (remaining>0.001 || weight<=0.0) return false;
    double var[5];
    for(int k=0;k<5;++k) var[k]=fmax(0.0,sq[k]/weight-(sum[k]/weight)*(sum[k]/weight));
    return sqrt(var[0]+var[1])<0.008 && sqrt(var[2]+var[3])<0.012 && sqrt(var[4])<0.010;
}
void Posture_Analyze(PostureAnalyzer* a,const PoseDescriptor* p,float dt,PostureFlags* out)
{
    if (!out) return;
    memset(out,0,sizeof(*out));
    if (!a || !Posture_IsUsable(p) || !isfinite(dt) || dt<0.0f) {
        if(a) Posture_ClearTransient(a);
        return;
    }
    if(dt>45.0f) Posture_ClearTransient(a);
    const float elapsed=a->has_previous && dt<=45.0f ? dt : 0.0f;
    a->has_previous=true;
    if(a->has_baseline) {
        const float width_ratio=p->shoulder_width/a->base_shoulder_width;
        out->leaning=latch(&a->leaning,width_ratio>1.15f,width_ratio>1.08f,elapsed);
        if(Posture_IsHeadUsable(p)) {
            const float neck_ratio=(p->neck_dy/p->shoulder_width)/(a->base_neck_dy/a->base_shoulder_width);
            out->head_down=latch(&a->head_down,neck_ratio<0.78f,neck_ratio<0.86f,elapsed);
        } else memset(&a->head_down,0,sizeof(a->head_down));
    }
    if(Posture_IsHeadUsable(p)) {
        if(elapsed>0.0f) {
            const int i=a->ring_head;
            a->ring_x[i]=p->center_x; a->ring_y[i]=p->center_y;
            a->ring_nose_x[i]=p->nose_x; a->ring_nose_y[i]=p->nose_y;
            a->ring_shoulder_w[i]=p->shoulder_width; a->ring_dt[i]=elapsed;
            a->ring_head=(i+1)%EG_STATIC_WINDOW;
            if(a->ring_count<EG_STATIC_WINDOW) ++a->ring_count;
        }
        out->static_posture=is_static(a);
    } else a->ring_count=a->ring_head=0;
    a->last_flags=*out;
}
