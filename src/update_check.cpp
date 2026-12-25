#include "update_check.h"

#include <shellapi.h>
#include <winhttp.h>

#include <cstdio>
#include <string>

namespace UpdateCheck {
namespace {

const wchar_t* kHost = L"api.github.com";
const wchar_t* kPath = L"/repos/Lee-shihao/EdgeGlow/releases/latest";
const wchar_t* kReleasePage = L"https://github.com/Lee-shihao/EdgeGlow/releases/latest";
const DWORD kTimeoutMs = 5000;
const size_t kMaxResponseBytes = 64 * 1024;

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

    InternetHandle session(WinHttpOpen(L"EdgeGlow", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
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

void OpenReleasePage(HWND owner)
{
    (void)ShellExecuteW(owner, L"open", kReleasePage,
                        nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace UpdateCheck
