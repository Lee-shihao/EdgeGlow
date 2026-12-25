#include "update_check.h"

#include "logger/logger.h"

#include <shellapi.h>
#include <winhttp.h>

#include <cstdio>
#include <string>
#include <vector>

namespace UpdateCheck {
namespace {

const wchar_t* kHost = L"api.github.com";
const wchar_t* kPath = L"/repos/Lee-shihao/EdgeGlow/releases/latest";
const wchar_t* kReleasePage = L"https://github.com/Lee-shihao/EdgeGlow/releases/latest";
const DWORD kTimeoutMs = 5000;
const size_t kMaxResponseBytes = 64 * 1024;
const unsigned long long kMaxDownloadBytes = 128ULL * 1024ULL * 1024ULL;
const unsigned long long kMinDownloadBytes = 512ULL * 1024ULL;

std::wstring Utf8ToWide(const std::string& text)
{
    if (text.empty()) {
        return std::wstring();
    }
    const int len = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
    if (len <= 1) {
        return std::wstring();
    }
    std::wstring wide(static_cast<size_t>(len) - 1, L'\0');
    (void)MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, &wide[0], len);
    return wide;
}

struct InternetHandle {
    HINTERNET handle = nullptr;

    explicit InternetHandle(HINTERNET h = nullptr) : handle(h) {}
    ~InternetHandle()
    {
        if (handle != nullptr) {
            (void)WinHttpCloseHandle(handle);
        }
    }
    InternetHandle(const InternetHandle&) = delete;
    InternetHandle& operator=(const InternetHandle&) = delete;
    bool valid() const { return handle != nullptr; }
};

} // namespace

const wchar_t* ReleasePageUrl()
{
    return kReleasePage;
}

bool FetchLatestVersion(std::string* out_version)
{
    if (out_version == nullptr) {
        return false;
    }

    InternetHandle session(WinHttpOpen(L"EdgeGlow", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.valid() ||
        !WinHttpSetTimeouts(session.handle, kTimeoutMs, kTimeoutMs, kTimeoutMs, kTimeoutMs)) {
        return false;
    }

    InternetHandle connect(WinHttpConnect(session.handle, kHost,
                                          INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connect.valid()) {
        return false;
    }

    InternetHandle request(WinHttpOpenRequest(
        connect.handle, L"GET", kPath, nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    if (!request.valid()) {
        return false;
    }

    if (!WinHttpSendRequest(request.handle,
                            L"User-Agent: EdgeGlow\r\nAccept: application/vnd.github+json\r\n",
                            -1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(request.handle, nullptr)) {
        return false;
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.handle,
                             WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                             WINHTTP_NO_HEADER_INDEX) ||
        status != 200) {
        return false;
    }

    std::string body;
    body.reserve(4096);
    for (;;) {
        DWORD available = 0;
        if (!WinHttpQueryDataAvailable(request.handle, &available)) {
            return false;
        }
        if (available == 0) {
            break;
        }
        if (body.size() + available > kMaxResponseBytes) {
            return false;
        }
        std::string chunk(available, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(request.handle, &chunk[0], available, &read)) {
            return false;
        }
        if (read == 0) {
            break;
        }
        chunk.resize(read);
        body += chunk;
    }

    char tag[64] = {};
    if (!ExtractTag(body.data(), body.size(), tag, sizeof(tag))) {
        return false;
    }
    int parts[4] = {};
    if (!ParseVersion(tag, parts)) {
        return false;
    }

    char normalized[64] = {};
    if (parts[3] != 0) {
        (void)snprintf(normalized, sizeof(normalized), "%d.%d.%d.%d",
                       parts[0], parts[1], parts[2], parts[3]);
    } else {
        (void)snprintf(normalized, sizeof(normalized), "%d.%d.%d",
                       parts[0], parts[1], parts[2]);
    }
    *out_version = normalized;
    return true;
}

std::string BuildInstallerUrl(const std::string& version, bool portable)
{
    std::string url = "https://github.com/Lee-shihao/EdgeGlow/releases/download/v";
    url += version;
    url += "/EdgeGlow-";
    url += portable ? "Portable-" : "Setup-";
    url += version;
    url += ".exe";
    return url;
}

std::wstring LocalInstallerFileName(const std::string& version, bool portable)
{
    std::wstring name = L"EdgeGlow-";
    name += portable ? L"Portable-" : L"Setup-";
    name += Utf8ToWide(version);
    name += L".exe";
    return name;
}

std::wstring UpdatesDirectory()
{
    wchar_t base[MAX_PATH] = {};
    const DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        return std::wstring(base, len) + L"\\EdgeGlow\\updates";
    }
    return L"EdgeGlow\\updates";
}

bool DownloadInstaller(const std::string& version, bool portable,
                       std::wstring* out_path, std::wstring* out_error)
{
    if (out_path == nullptr) {
        return false;
    }
    out_path->clear();
    if (out_error != nullptr) {
        out_error->clear();
    }
    const auto fail = [&](const wchar_t* message) -> bool {
        if (out_error != nullptr) {
            *out_error = message;
        }
        return false;
    };

    int parts[4] = {};
    if (!ParseVersion(version.c_str(), parts)) {
        return fail(L"invalid version");
    }

    const std::wstring dir = UpdatesDirectory();
    if (!Log_EnsureDirectory(dir.c_str())) {
        return fail(L"cannot create update directory");
    }
    const std::wstring finalPath = dir + L"\\" + LocalInstallerFileName(version, portable);
    const std::wstring tempPath = finalPath + L".part";
    (void)DeleteFileW(tempPath.c_str());

    const std::string url = BuildInstallerUrl(version, portable);
    const std::wstring wurl = Utf8ToWide(url);
    URL_COMPONENTSW components = {};
    components.dwStructSize = sizeof(components);
    wchar_t host[128] = {};
    wchar_t urlPath[512] = {};
    components.lpszHostName = host;
    components.dwHostNameLength = static_cast<DWORD>(sizeof(host) / sizeof(host[0]));
    components.lpszUrlPath = urlPath;
    components.dwUrlPathLength = static_cast<DWORD>(sizeof(urlPath) / sizeof(urlPath[0]));
    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &components)) {
        return fail(L"invalid update url");
    }

    HANDLE file = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return fail(L"cannot create update file");
    }

    bool downloaded = false;
    const wchar_t* errorText = L"download failed";
    {
        InternetHandle session(WinHttpOpen(L"EdgeGlow", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                           WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
        if (!session.valid() ||
            !WinHttpSetTimeouts(session.handle, 10000, 10000, 15000, 30000)) {
            errorText = L"cannot init network";
        } else {
            InternetHandle connect(WinHttpConnect(session.handle, host, components.nPort, 0));
            if (!connect.valid()) {
                errorText = L"cannot connect";
            } else {
                InternetHandle request(WinHttpOpenRequest(
                    connect.handle, L"GET", urlPath, nullptr, WINHTTP_NO_REFERER,
                    WINHTTP_DEFAULT_ACCEPT_TYPES,
                    components.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0));
                if (!request.valid()) {
                    errorText = L"cannot create request";
                } else {
                    DWORD redirectPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
                    (void)WinHttpSetOption(request.handle, WINHTTP_OPTION_REDIRECT_POLICY,
                                           &redirectPolicy, sizeof(redirectPolicy));
                    if (!WinHttpSendRequest(request.handle,
                                            L"User-Agent: EdgeGlow\r\nAccept: application/octet-stream\r\n",
                                            -1, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
                        !WinHttpReceiveResponse(request.handle, nullptr)) {
                        errorText = L"request failed";
                    } else {
                        DWORD status = 0;
                        DWORD statusSize = sizeof(status);
                        if (!WinHttpQueryHeaders(request.handle,
                                                 WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                                 WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize,
                                                 WINHTTP_NO_HEADER_INDEX) ||
                            status != 200) {
                            errorText = L"server returned error";
                        } else {
                            DWORD contentLength = 0;
                            DWORD lengthSize = sizeof(contentLength);
                            if (WinHttpQueryHeaders(request.handle,
                                                    WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                                    WINHTTP_HEADER_NAME_BY_INDEX, &contentLength,
                                                    &lengthSize, WINHTTP_NO_HEADER_INDEX) &&
                                (contentLength < kMinDownloadBytes || contentLength > kMaxDownloadBytes)) {
                                errorText = L"unexpected file size";
                            } else {
                                unsigned long long total = 0;
                                bool firstChunk = true;
                                bool hasMz = false;
                                bool ok = true;
                                for (;;) {
                                    DWORD available = 0;
                                    if (!WinHttpQueryDataAvailable(request.handle, &available)) {
                                        ok = false;
                                        errorText = L"read failed";
                                        break;
                                    }
                                    if (available == 0) {
                                        break;
                                    }
                                    if (available > 256 * 1024) {
                                        available = 256 * 1024;
                                    }
                                    std::vector<char> buffer(available);
                                    DWORD read = 0;
                                    if (!WinHttpReadData(request.handle, buffer.data(), available, &read)) {
                                        ok = false;
                                        errorText = L"read failed";
                                        break;
                                    }
                                    if (read == 0) {
                                        break;
                                    }
                                    if (firstChunk) {
                                        firstChunk = false;
                                        hasMz = read >= 2 && buffer[0] == 'M' && buffer[1] == 'Z';
                                    }
                                    if (total + read > kMaxDownloadBytes) {
                                        ok = false;
                                        errorText = L"file too large";
                                        break;
                                    }
                                    DWORD written = 0;
                                    if (!WriteFile(file, buffer.data(), read, &written, nullptr) ||
                                        written != read) {
                                        ok = false;
                                        errorText = L"write failed";
                                        break;
                                    }
                                    total += read;
                                }
                                if (ok && total < kMinDownloadBytes) {
                                    ok = false;
                                    errorText = L"file too small";
                                }
                                if (ok && !hasMz) {
                                    ok = false;
                                    errorText = L"not a windows executable";
                                }
                                downloaded = ok;
                            }
                        }
                    }
                }
            }
        }
    }
    CloseHandle(file);

    if (!downloaded) {
        (void)DeleteFileW(tempPath.c_str());
        if (out_error != nullptr) {
            *out_error = errorText;
        }
        return false;
    }
    if (!MoveFileExW(tempPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        (void)DeleteFileW(tempPath.c_str());
        return fail(L"cannot finalize update file");
    }
    *out_path = finalPath;
    return true;
}

void CleanupOldDownloads(const std::string& keep_version)
{
    const std::wstring dir = UpdatesDirectory();
    const std::wstring pattern = dir + L"\\EdgeGlow-*.exe*";
    WIN32_FIND_DATAW data = {};
    HANDLE find = FindFirstFileW(pattern.c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return;
    }
    const std::wstring keepSetup = LocalInstallerFileName(keep_version, false);
    const std::wstring keepPortable = LocalInstallerFileName(keep_version, true);
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        const std::wstring name(data.cFileName);
        if (name == keepSetup || name == keepPortable ||
            name == keepSetup + L".part" || name == keepPortable + L".part") {
            continue;
        }
        (void)DeleteFileW((dir + L"\\" + name).c_str());
    } while (FindNextFileW(find, &data));
    (void)FindClose(find);
}

void OpenReleasePage(HWND owner)
{
    (void)ShellExecuteW(owner, L"open", kReleasePage,
                        nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace UpdateCheck
