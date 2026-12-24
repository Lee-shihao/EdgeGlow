#pragma once
#include "posture.h"
#include <cstdint>
#include <cmath>
// 姿态提示独立于工作负荷：持续不良姿态 30 秒，提示 6 秒，冷却 10 分钟。
class PostureReminder {
public:
    bool update(uint64_t now, float dt, bool reliable, const PostureFlags& flags) {
        if(!reliable || !std::isfinite(dt) || dt<0.0f || dt>45.0f) { bad_sec_=0; return false; }
        bad_sec_=Posture_IsPoor(&flags) ? bad_sec_+dt : 0.0f;
        if(now<next_allowed_ || (bad_sec_<30.0f && !flags.static_posture)) return false;
        next_allowed_=now+600000;
        bad_sec_=0;
        return true;
    }
    void reset() { bad_sec_=0; next_allowed_=0; }
private:
    float bad_sec_=0;
    uint64_t next_allowed_=0;
};
