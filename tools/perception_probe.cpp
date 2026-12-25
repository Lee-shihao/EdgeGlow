// Local integration probe. No images are stored or transmitted.
#include "camera_mf.h"
#include "camera_geometry.h"
#include "inference.h"
#include "logger/logger.h"
#include "presence.h"
#include <windows.h>
#include <cstdio>
#include <cstring>
#include <vector>
#include <fstream>
#include <string>

static void report(const uint8_t* rgb, float luma, const CaptureTransform& transform)
{
    float kp[17][3]{};
    const bool ok=Inference_Run(rgb,kp,nullptr);
    const bool geometry=ok && Camera_NormalizeKeypoints(kp,transform);
    auto r=Presence_Evaluate(kp);
    if(!geometry || !Presence_ImageUsable(luma)) r.evidence=PRESENCE_EVIDENCE_ABSENT;
    std::printf("inferred=%d luma=%.1f evidence=%d score=%.3f geometry=%d\n",
                ok,luma,r.evidence,r.confidence,r.geometry_ok);
}
int main(int argc,char** argv)
{
    Log_Init();
    if(!Inference_Init()) return 2;
    std::vector<uint8_t> rgb(192*192*3);
    if(argc>1 && std::strcmp(argv[1],"--camera")==0) {
        if(!Camera_InitSubsystem()) return 3;
        for(int i=0;i<3;++i) {
            CaptureFrame frame;frame.rgb192=rgb.data();CaptureTransform t{};
            const auto start=GetTickCount64();
            auto status=Camera_Capture(&frame,&t,nullptr);
            std::printf("capture=%d duration_ms=%llu size=%dx%d content=%dx%d ",
                static_cast<int>(status),GetTickCount64()-start,t.src_width,t.src_height,t.content_width,t.content_height);
            if(status==CaptureStatus::SUCCESS) report(rgb.data(),frame.avg_luma,t); else std::printf("\n");
        }
        // Cancellation is checked before requesting a media sample.
        HANDLE event=CreateEventW(nullptr,TRUE,TRUE,nullptr);
        CaptureFrame frame;frame.rgb192=rgb.data();CaptureTransform t{};
        const auto start=GetTickCount64();auto cancelled=Camera_Capture(&frame,&t,event);
        std::printf("cancelled=%d duration_ms=%llu\n",static_cast<int>(cancelled),GetTickCount64()-start);
        CloseHandle(event);Camera_ShutdownSubsystem();
    } else if(argc>1) {
        // Existing P6 192x192 local diagnostic frames; caller supplies original 16:9 transform.
        int present=0,absent=0,unknown=0,total=0;
        for(int i=1;i<argc;++i) {
            std::ifstream f(argv[i],std::ios::binary);std::string magic;int w,h,max;
            f>>magic>>w>>h>>max;f.get();
            if(magic!="P6"||w!=192||h!=192||max!=255) continue;
            f.read(reinterpret_cast<char*>(rgb.data()),rgb.size());if(!f)continue;
            float kp[17][3]{};if(!Inference_Run(rgb.data(),kp,nullptr))return 4;
            CaptureTransform t{};t.content_width=192;t.content_height=108;t.content_y=42;
            double luma=0;
            for(int y=42;y<150;++y)for(int x=0;x<192;++x) {
                int j=(y*192+x)*3;luma+=.299*rgb[j]+.587*rgb[j+1]+.114*rgb[j+2];
            }
            luma/=192*108;
            const bool geometry=Camera_NormalizeKeypoints(kp,t);
            auto r=Presence_Evaluate(kp);
            if(!geometry||!Presence_ImageUsable(static_cast<float>(luma)))r.evidence=PRESENCE_EVIDENCE_ABSENT;
            ++total;if(r.evidence==PRESENCE_EVIDENCE_PRESENT)++present;
            else if(r.evidence==PRESENCE_EVIDENCE_ABSENT)++absent;else++unknown;
        }
        std::printf("replay_frames=%d present=%d absent=%d unknown=%d (unlabelled; not accuracy)\n",total,present,absent,unknown);
    } else {
        CaptureTransform t{};t.content_width=t.content_height=192;
        for(int level:{0,10,128,235,255}) {
            std::fill(rgb.begin(),rgb.end(),static_cast<uint8_t>(level));
            report(rgb.data(),static_cast<float>(level),t);
        }
    }
    SecureZeroMemory(rgb.data(),rgb.size());
    Inference_Shutdown();Log_Shutdown();return 0;
}
