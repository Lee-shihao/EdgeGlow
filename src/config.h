#ifndef EDGEGLOW_CONFIG_H
#define EDGEGLOW_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct EdgeGlowConfig {
    int   work_duration_sec;    // 标准连续工作时长阈值，默认 3000（50 分钟）
    int   rest_duration_sec;    // 离开恢复时间常数，默认 600（10 分钟）
    int   sample_interval_sec;  // 摄像头间歇采样周期，默认 8
    int   log_level;            // 0 TRACE ~ 4 ERROR，默认 2 INFO

    int   glow_color_rgb;       // 0x00RRGGBB，默认 0x00EB2D2D
    int   min_width_px;         // 初始光晕宽度，默认 16
    int   max_width_px;         // 最大光晕宽度，默认 40
    int   max_alpha;            // 呼吸峰值透明度，默认 175

    bool  has_baseline;
    float base_shoulder_width;
    float base_neck_dy;
} EdgeGlowConfig;

// 定位配置文件（优先可执行文件同级目录，写入失败时回退到 %LOCALAPPDATA%\EdgeGlow）并加载。
void Config_Init(void);

// 返回只读配置快照；Config_Init 之后为进程中常驻的静态对象。
const EdgeGlowConfig* Config_Get(void);

// 获取当前 ini 文件的完整路径（供诊断/日志使用）。
const wchar_t* Config_GetIniPath(void);

// 写回全部配置项；任一写入失败返回 false。
bool Config_WriteAll(void);

// 写回坐姿校准基准；全部写入成功后才更新内存状态并返回 true。
bool Config_WriteBaseline(float shoulder_width, float neck_dy);

// 持久化日志级别。
bool Config_SaveLogLevel(int log_level);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_CONFIG_H */
