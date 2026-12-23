#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// 在位判定调试留证：当日志级别为 DEBUG 或 TRACE 时，把每次采样实际用于
// 推理的 192x192 RGB24 画面写成 PPM 到 <日志目录>\presence\，用于事后分析
// 误判样本的关键点/亮度/画面特征。
//
// 仅在调试级别启用，生产（INFO）级别不产生任何文件。
// 每次运行保留最近 kPresenceDumpMaxFiles 张，超出后按序号覆盖最旧的，
// 避免长期开启 DEBUG 时无限占用磁盘。

#define EG_PRESENCE_DUMP_MAX_FILES 200

// 由 Config 加载的日志级别决定；level <= LOG_LEVEL_DEBUG(1) 时启用。
void PresenceDump_SetLevel(int log_level);

// 返回调试图像是否开启（即当前日志级别为 DEBUG 或 TRACE）。
int PresenceDump_Enabled(void);

// 保存一帧 192x192 RGB24 画面。返回最近一次写入的文件全路径（静态缓冲区）；
// 未启用或失败时返回 NULL。调用方无需关心目录创建与环形覆盖细节。
const wchar_t* PresenceDump_SaveFrame(const uint8_t* rgb192);

// 返回最近一次写入的文件全路径（未写入过返回空串）。
const wchar_t* PresenceDump_LastPath(void);

#ifdef __cplusplus
}
#endif
