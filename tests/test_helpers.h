#pragma once

#include <string>

void InitializeTestEnvironment();
void CleanupTestEnvironment();

std::wstring ExeDirectory();
std::wstring TestTempDirectory();
std::wstring TestAppDataDirectory();
std::wstring ExeIniPath();
std::wstring FallbackIniPath();

bool FileExists(const std::wstring& path);
bool DirectoryExists(const std::wstring& path);
bool DeleteFileIfExists(const std::wstring& path);
bool DeleteDirectoryIfExists(const std::wstring& path);
bool RemoveTree(const std::wstring& path);
bool EnsureDirectory(const std::wstring& path);
bool WriteFileText(const std::wstring& path, const std::string& content);
std::string ReadFileBytes(const std::wstring& path);
std::wstring ReadFileUtf8Wide(const std::wstring& path);

std::string NarrowAscii(const std::wstring& text);
std::wstring WidenAscii(const std::string& text);
