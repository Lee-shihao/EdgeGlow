#include "test_helpers.h"

#include <windows.h>

#include <vector>

namespace {

std::wstring JoinPath(const std::wstring& left, const std::wstring& right)
{
    if (left.empty()) {
        return right;
    }
    if (left.back() == L'\\' || left.back() == L'/') {
        return left + right;
    }
    return left + L"\\" + right;
}

std::wstring GetModuleDirectory()
{
    wchar_t modulePath[MAX_PATH] = {};
    const DWORD length = GetModuleFileNameW(nullptr, modulePath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return L".";
    }
    std::wstring path(modulePath);
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return L".";
    }
    return path.substr(0, slash);
}

bool CreateSingleDirectory(const std::wstring& path)
{
    if (CreateDirectoryW(path.c_str(), nullptr)) {
        return true;
    }
    return GetLastError() == ERROR_ALREADY_EXISTS;
}

} // namespace

std::wstring ExeDirectory()
{
    static const std::wstring directory = GetModuleDirectory();
    return directory;
}

std::wstring TestTempDirectory()
{
    return JoinPath(ExeDirectory(), L"test_tmp");
}

std::wstring TestAppDataDirectory()
{
    return JoinPath(TestTempDirectory(), L"appdata");
}

std::wstring ExeIniPath()
{
    return JoinPath(ExeDirectory(), L"edgeglow.ini");
}

std::wstring FallbackIniPath()
{
    return JoinPath(JoinPath(TestAppDataDirectory(), L"EdgeGlow"), L"edgeglow.ini");
}

bool EnsureDirectory(const std::wstring& path)
{
    if (path.empty()) {
        return false;
    }
    std::wstring current;
    for (size_t i = 0; i < path.size(); ++i) {
        const wchar_t ch = path[i];
        current.push_back(ch);
        if ((ch == L'\\' || ch == L'/') && i > 2) {
            const std::wstring directory = current.substr(0, current.size() - 1);
            if (!CreateSingleDirectory(directory)) {
                return false;
            }
        }
    }
    return CreateSingleDirectory(path);
}

bool FileExists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool DirectoryExists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool DeleteFileIfExists(const std::wstring& path)
{
    if (DeleteFileW(path.c_str())) {
        return true;
    }
    return GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool DeleteDirectoryIfExists(const std::wstring& path)
{
    if (RemoveDirectoryW(path.c_str())) {
        return true;
    }
    return GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool RemoveTree(const std::wstring& path)
{
    if (!DirectoryExists(path)) {
        if (FileExists(path)) {
            return DeleteFileIfExists(path);
        }
        return true;
    }

    const std::wstring pattern = JoinPath(path, L"*");
    WIN32_FIND_DATAW data = {};
    HANDLE handle = FindFirstFileW(pattern.c_str(), &data);
    if (handle != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0) {
                continue;
            }
            const std::wstring child = JoinPath(path, data.cFileName);
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                RemoveTree(child);
            } else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(handle, &data));
        FindClose(handle);
    }
    return RemoveDirectoryW(path.c_str()) != FALSE || GetLastError() == ERROR_FILE_NOT_FOUND;
}

bool WriteFileText(const std::wstring& path, const std::string& content)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok = content.empty() ||
                    WriteFile(file, content.data(), static_cast<DWORD>(content.size()),
                              &written, nullptr) != FALSE;
    CloseHandle(file);
    return ok;
}

std::string ReadFileBytes(const std::wstring& path)
{
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                              nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return std::string();
    }
    LARGE_INTEGER size = {};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0) {
        CloseHandle(file);
        return std::string();
    }
    std::string content(static_cast<size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    const bool ok = ReadFile(file, &content[0], static_cast<DWORD>(content.size()),
                             &read, nullptr) != FALSE;
    CloseHandle(file);
    if (!ok) {
        return std::string();
    }
    content.resize(read);
    return content;
}

std::wstring ReadFileUtf8Wide(const std::wstring& path)
{
    const std::string bytes = ReadFileBytes(path);
    if (bytes.empty()) {
        return std::wstring();
    }
    // Skip UTF-8 BOM if present.
    size_t offset = 0;
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        offset = 3;
    }
    const int wideLength = MultiByteToWideChar(CP_UTF8, 0, bytes.data() + offset,
                                               static_cast<int>(bytes.size() - offset),
                                               nullptr, 0);
    if (wideLength <= 0) {
        return std::wstring();
    }
    std::wstring wide(static_cast<size_t>(wideLength), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data() + offset,
                        static_cast<int>(bytes.size() - offset),
                        &wide[0], wideLength);
    return wide;
}

std::string NarrowAscii(const std::wstring& text)
{
    std::string result;
    result.reserve(text.size());
    for (wchar_t ch : text) {
        result.push_back(ch < 128 ? static_cast<char>(ch) : '?');
    }
    return result;
}

std::wstring WidenAscii(const std::string& text)
{
    std::wstring result;
    result.reserve(text.size());
    for (char ch : text) {
        result.push_back(static_cast<wchar_t>(static_cast<unsigned char>(ch)));
    }
    return result;
}

void InitializeTestEnvironment()
{
    RemoveTree(TestTempDirectory());
    DeleteFileIfExists(ExeIniPath());
    EnsureDirectory(TestTempDirectory());
    EnsureDirectory(TestAppDataDirectory());
    EnsureDirectory(JoinPath(TestAppDataDirectory(), L"EdgeGlow"));
    SetEnvironmentVariableW(L"LOCALAPPDATA", TestAppDataDirectory().c_str());
}

void CleanupTestEnvironment()
{
    RemoveTree(TestTempDirectory());
    DeleteFileIfExists(ExeIniPath());
    DeleteDirectoryIfExists(ExeIniPath());
}
