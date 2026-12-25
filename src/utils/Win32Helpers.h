#pragma once

#include <windows.h>
#include <string>
#include <vector>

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

struct ChromeProfileInfo {
    std::wstring directory;   // e.g. L"Profile 4", L"Default"
    std::wstring displayName; // e.g. L"Tony", L"Mambo"
    std::wstring iconPath;    // e.g. L"...\User Data\Profile 4\Google Profile.ico"
};

bool ResolveShortcut(const std::wstring& lnkPath, ShortcutInfo& out);
std::wstring GetProcessImagePath(DWORD pid);
enum class FilePickerMode {
    AppsMulti,
    IconSingle
};

bool FileExists(const std::wstring& path);
bool IsProcessElevated();
bool RestartAsAdmin();
bool IsAutoStartTaskEnabled();
bool IsLegacyAutoStartEnabled();
bool IsAutoStartEnabled();
bool SetAutoStartEnabled(bool enabled);
bool SetAutoStartTaskDirect(bool enabled);
bool ShowIsolatedFilePicker(FilePickerMode mode, std::vector<std::wstring>& outPaths);
int RunFilePickerHelper(FilePickerMode mode);
bool IsChromeExePath(const std::wstring& normalizedExeLower);
std::vector<ChromeProfileInfo> QueryChromeProfiles();

} // namespace litedock
