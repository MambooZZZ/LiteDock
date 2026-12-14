#pragma once

#include <windows.h>
#include <string>

namespace litedock {

std::wstring Utf8ToWide(const std::string& utf8);
std::string WideToUtf8(const std::wstring& wide);
std::wstring ToLower(std::wstring s);
std::wstring GetExeDirectory();
std::wstring NormalizePathLower(const std::wstring& path);

struct ShortcutInfo {
    std::wstring targetPath;
    std::wstring arguments;
    std::wstring workingDir;
    std::wstring iconPath;
    int iconIndex = 0;
};

bool ResolveShortcut(const std::wstring& lnkPath, ShortcutInfo& out);
std::wstring GetProcessImagePath(DWORD pid);
bool FileExists(const std::wstring& path);
bool IsAutoStartEnabled();
bool SetAutoStartEnabled(bool enabled);

} // namespace litedock
