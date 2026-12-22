#ifndef EDGEGLOW_CONFIG_H
#define EDGEGLOW_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EdgeGlowConfig {
    int   work_duration_sec;    // 标准连续工作时长阈值，默认 2700
    int   rest_duration_sec;    // 离开重置所需休息时长，默认 180
    int   sample_interval_sec;  // 摄像头间歇采样周期，默认 8

    int   glow_color_rgb;       // 0x00RRGGBB，默认 0x00EB2D2D
    int   min_width_px;         // 初始光晕宽度，默认 16
    int   max_width_px;         // 最大光晕宽度，默认 40
    int   max_alpha;            // 呼吸峰值透明度，默认 175

    bool  has_baseline;
    float base_shoulder_width;
    float base_neck_dy;
} EdgeGlowConfig;

// 定位到可执行文件同级目录的 edgeglow.ini 并加载全部配置项。
void Config_Init(void);

// 返回只读配置快照；Config_Init 之后为进程中常驻的静态对象。
const EdgeGlowConfig* Config_Get(void);

// 获取 ini 文件的完整路径（供诊断/日志使用）。
const wchar_t* Config_GetIniPath(void);

// 写回全部配置项。
bool Config_WriteAll(void);

// 写回坐姿校准基准。
bool Config_WriteBaseline(float shoulder_width, float neck_dy);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_CONFIG_H */
