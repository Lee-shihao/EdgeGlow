#ifndef EDGEGLOW_CONFIG_H
#define EDGEGLOW_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 工作/休息节律（分钟）：默认采用 50 分钟工作 / 10 分钟休息的建议节律，可在状态面板中配置。
#define EG_RHYTHM_WORK_DEFAULT_MIN 50
#define EG_RHYTHM_REST_DEFAULT_MIN 10
#define EG_RHYTHM_WORK_MIN_MIN 5
#define EG_RHYTHM_WORK_MAX_MIN 240
#define EG_RHYTHM_REST_MIN_MIN 5
#define EG_RHYTHM_REST_MAX_MIN 120

typedef struct EdgeGlowConfig {
    int   sample_interval_sec;  // 摄像头间歇采样周期，默认 5
    int   log_level;            // 0 TRACE ~ 4 ERROR，默认 2 INFO
    int   work_duration_min;    // 工作节律（分钟），默认 50
    int   rest_duration_min;    // 休息节律（分钟），默认 10

    int   glow_color_rgb;       // 0x00RRGGBB，默认 0x00E88977
    int   min_width_px;         // 初始光晕宽度，默认 12
    int   max_width_px;         // 最大光晕宽度，默认 28
    int   max_alpha;            // 呼吸峰值透明度，默认 120
    bool  glow_motion;          // false: 静态提示，避免持续动态刺激
    bool  auto_check_update;    // 自动检查 GitHub 新版本，默认关闭

    bool  has_baseline;
    float base_shoulder_width;
    float base_neck_dy;
    float base_aspect_ratio;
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
bool Config_WriteBaseline(float shoulder_width, float neck_dy, float aspect_ratio);

// 持久化日志级别。
bool Config_SaveLogLevel(int log_level);
bool Config_SaveGlow(int color_rgb, bool motion);
bool Config_SaveAutoCheckUpdate(bool enabled);
// 持久化工作/休息节律（分钟）；越界值会被夹取到允许范围。
bool Config_SaveRhythm(int work_min, int rest_min);

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_CONFIG_H */
