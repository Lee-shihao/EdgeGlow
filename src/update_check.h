#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <windows.h>

namespace UpdateCheck {

// 解析 "1.2.3" 或 "v1.2.3" 为 4 段版本号；至少一段、每段 1~9 位数字。
inline bool ParseVersion(const char* text, int out[4])
{
    if (text == nullptr) {
        return false;
    }
    if (*text == 'v' || *text == 'V') {
        ++text;
    }
    int parts[4] = {0, 0, 0, 0};
    int count = 0;
    const char* p = text;
    while (*p != '\0') {
        if (*p < '0' || *p > '9') {
            return false;
        }
        long long value = 0;
        int digits = 0;
        while (*p >= '0' && *p <= '9') {
            value = value * 10 + (*p - '0');
            if (value > 1000000000) {
                return false;
            }
            ++digits;
            ++p;
        }
        if (digits > 9 || count >= 4) {
            return false;
        }
        parts[count++] = value;
        if (*p == '.') {
            ++p;
            if (*p == '\0') {
                return false;
            }
        } else if (*p != '\0') {
            return false;
        }
    }
    if (count == 0) {
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        out[i] = parts[i];
    }
    return true;
}

inline bool IsNewer(const int remote[4], const int local[4])
{
    for (int i = 0; i < 4; ++i) {
        if (remote[i] != local[i]) {
            return remote[i] > local[i];
        }
    }
    return false;
}

// 从 releases/latest 的 JSON 响应中提取 "tag_name" 字符串值。
inline bool ExtractTag(const char* json, size_t length, char* out, size_t capacity)
{
    static const char key[] = "\"tag_name\"";
    constexpr size_t keyLen = sizeof(key) - 1;
    if (json == nullptr || out == nullptr || capacity < 2 || length < keyLen + 3) {
        return false;
    }
    for (size_t i = 0; i + keyLen < length; ++i) {
        if (json[i] != '"' || strncmp(json + i, key, keyLen) != 0) {
            continue;
        }
        size_t pos = i + keyLen;
        while (pos < length && (json[pos] == ' ' || json[pos] == '\t' ||
                                json[pos] == '\r' || json[pos] == '\n')) {
            ++pos;
        }
        if (pos >= length || json[pos] != ':') {
            return false;
        }
        ++pos;
        while (pos < length && (json[pos] == ' ' || json[pos] == '\t' ||
                                json[pos] == '\r' || json[pos] == '\n')) {
            ++pos;
        }
        if (pos >= length || json[pos] != '"') {
            return false;
        }
        ++pos;
        size_t written = 0;
        while (pos < length && json[pos] != '"' && json[pos] != '\\') {
            if (written + 1 >= capacity) {
                return false;
            }
            out[written++] = json[pos++];
        }
        if (pos >= length || json[pos] != '"' || written == 0) {
            return false;
        }
        out[written] = '\0';
        return true;
    }
    return false;
}

// 后台单次检查：HTTPS GET GitHub Releases latest，输出规范化 ASCII 版本号 "X.Y.Z"。
// 网络/解析/超时等任何失败均返回 false，调用方静默忽略。
bool FetchLatestVersion(std::string* out_version);

// 依据 GitHub Release 资产命名规则生成安装包下载地址：
//   https://github.com/Lee-shihao/EdgeGlow/releases/download/v<ver>/EdgeGlow-Setup-<ver>.exe
//   portable=true 时使用 EdgeGlow-Portable-<ver>.exe。
std::string BuildInstallerUrl(const std::string& version, bool portable);

// 本地安装包文件名（EdgeGlow-Setup-<ver>.exe / EdgeGlow-Portable-<ver>.exe）。
std::wstring LocalInstallerFileName(const std::string& version, bool portable);

// 本地更新下载目录：%LOCALAPPDATA%\EdgeGlow\updates
std::wstring UpdatesDirectory();

// 后台下载更新安装包到 UpdatesDirectory()，成功返回 true 并写出本地完整路径。
// 下载使用 HTTPS（自动跟随 GitHub 重定向），写入临时 .part 后原子替换；
// 校验 HTTP 200、文件大小与 PE 头（MZ）。失败时 out_error 给出简要原因。
bool DownloadInstaller(const std::string& version, bool portable,
                       std::wstring* out_path, std::wstring* out_error);

// 删除 updates 目录中除 keep_version 外的旧安装包（含残留 .part）。
void CleanupOldDownloads(const std::string& keep_version);

// 打开官方 Release 页面（作为下载失败时的手动回退）。
void OpenReleasePage(HWND owner);

const wchar_t* ReleasePageUrl();

} // namespace UpdateCheck
