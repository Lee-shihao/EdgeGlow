#ifndef EDGEGLOW_LOGGER_H
#define EDGEGLOW_LOGGER_H

#include <stdbool.h>
#include <wchar.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum LogLevel {
    LOG_LEVEL_TRACE = 0,
    LOG_LEVEL_DEBUG = 1,
    LOG_LEVEL_INFO = 2,
    LOG_LEVEL_WARN = 3,
    LOG_LEVEL_ERROR = 4
} LogLevel;

#define EG_LOG_RECENT_CAPACITY 16
#define EG_LOG_MESSAGE_CAPACITY 1024
typedef struct LogRecentEntry {
    unsigned short hour;
    unsigned short minute;
    unsigned short second;
    int level;
    wchar_t message[EG_LOG_MESSAGE_CAPACITY];
} LogRecentEntry;

void Log_Init(void);
void Log_Shutdown(void);
void Log_SetLevel(LogLevel level);
LogLevel Log_GetLevel(void);
const wchar_t* Log_GetLevelName(void);

// %LOCALAPPDATA%\EdgeGlow
const wchar_t* Log_GetBaseDirectory(void);
// %LOCALAPPDATA%\EdgeGlow\logs
const wchar_t* Log_GetDirectory(void);
// Current daily log file (empty until first write).
const wchar_t* Log_GetCurrentFilePath(void);

bool Log_EnsureDirectory(const wchar_t* path);

void Log_Write(LogLevel level, const wchar_t* fmt, ...);
void Log_Win32Error(LogLevel level, const wchar_t* context, unsigned long error_code);

// 返回最近 max_count 条日志（按时间从旧到新），最多 EG_LOG_RECENT_CAPACITY 条。
int Log_GetRecentEntries(LogRecentEntry* out, int max_count);

// 设置单日志文件上限（字节），范围 [4096, 64 MiB]；返回是否接受。
bool Log_SetMaxFileBytes(long long limit);

#define LOG_TRACE(...) Log_Write(LOG_LEVEL_TRACE, __VA_ARGS__)
#define LOG_DEBUG(...) Log_Write(LOG_LEVEL_DEBUG, __VA_ARGS__)
#define LOG_INFO(...)  Log_Write(LOG_LEVEL_INFO, __VA_ARGS__)
#define LOG_WARN(...)  Log_Write(LOG_LEVEL_WARN, __VA_ARGS__)
#define LOG_ERROR(...) Log_Write(LOG_LEVEL_ERROR, __VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif /* EDGEGLOW_LOGGER_H */
