#pragma once
#include "camera_mf.h"
#include "presence.h"
#include <cmath>
// 去掉 padding 偏移，但保持 x/y 同尺度（每单位均为模型输入 192 像素）。
// 返回 false 表示高分点落在有效画面外或输出非法，禁止将其当作无人。
inline bool Camera_NormalizeKeypoints(float kp[EG_KEYPOINT_COUNT][3], const CaptureTransform& t)
{
    if(t.content_width<=0 || t.content_height<=0) return false;
    bool reliable=true;
    for(int k=0;k<EG_KEYPOINT_COUNT;++k) {
        const float x=kp[k][1]*192.0f-t.content_x;
        const float y=kp[k][0]*192.0f-t.content_y;
        const bool valid=std::isfinite(x)&&std::isfinite(y)&&std::isfinite(kp[k][2])&&
                         kp[k][2]>=0.0f&&kp[k][2]<=1.0f&&
                         x>=0.0f&&x<t.content_width&&y>=0.0f&&y<t.content_height;
        if(!valid) {
            if((k==0||k==3||k==4||k==5||k==6) &&
               (!std::isfinite(kp[k][2])||kp[k][2]>=EG_PRESENCE_CONF)) reliable=false;
            kp[k][2]=0.0f;
        }
        kp[k][1]=std::isfinite(x)?x/192.0f:-1.0f;
        kp[k][0]=std::isfinite(y)?y/192.0f:-1.0f;
    }
    return reliable;
}
