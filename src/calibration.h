#pragma once
#include "posture.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <cmath>

// 一次请求启动一个有期限的会话，收集稳定的连续样本；中断重新开始统计。
class CalibrationSession {
public:
    enum class Result { Waiting, Ready, Failed };
    void start(uint64_t now) { active_=true; started_=now; count_=0; }
    void cancel() { active_=false; count_=0; }
    bool active() const { return active_; }
    int progress() const { return count_; }
    Result update(uint64_t now,const PoseDescriptor* p,float* width,float* depth) {
        if(!active_) return Result::Waiting;
        if(now<started_ || now-started_>=30000) { cancel(); return Result::Failed; }
        if(!Posture_IsHeadUsable(p) || !Posture_BaselineValid(p->shoulder_width,p->neck_dy)) {
            count_=0; return Result::Waiting;
        }
        if(count_>0 && (now<=last_ || now-last_>5000)) count_=0;
        if(count_>0 && (std::fabs(p->shoulder_width/widths_[0]-1.0f)>0.10f ||
                       std::fabs((p->neck_dy/p->shoulder_width)/ratios_[0]-1.0f)>0.10f)) count_=0;
        if(count_==0) first_=now;
        last_=now;
        widths_[count_]=p->shoulder_width;
        ratios_[count_]=p->neck_dy/p->shoulder_width;
        ++count_;
        if(count_<5 || now-first_<4000) {
            if(count_==5) count_=4;
            return Result::Waiting;
        }
        auto w=widths_,r=ratios_;
        std::sort(w.begin(),w.end()); std::sort(r.begin(),r.end());
        *width=w[2]; *depth=w[2]*r[2];
        cancel();
        return Result::Ready;
    }
private:
    bool active_=false;
    int count_=0;
    uint64_t started_=0,first_=0,last_=0;
    std::array<float,5> widths_{},ratios_{};
};
