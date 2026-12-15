#include "utils/Win32Helpers.h"
#include "utils/SimpleJson.h"

#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>
#include <fstream>
#include <sstream>
#include <unordered_map>

using Microsoft::WRL::ComPtr;

namespace litedock {

std::wstring Utf8ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string WideToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::wstring ToLower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return s;
}

std::wstring GetExeDirectory() {
    wchar_t buf[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return L".";
    PathRemoveFileSpecW(buf);
    return buf;
}

std::wstring NormalizePathLower(const std::wstring& path) {
    if (path.empty()) return {};
    wchar_t full[MAX_PATH * 2] = {};
    DWORD len = GetFullPathNameW(path.c_str(), MAX_PATH * 2, full, nullptr);
    std::wstring res = (len > 0 && len < MAX_PATH * 2) ? std::wstring(full, len) : path;
    std::replace(res.begin(), res.end(), L'/', L'\\');
    return ToLower(res);
}

bool ResolveShortcut(const std::wstring& lnkPath, ShortcutInfo& out) {
    ComPtr<IShellLinkW> link;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
    if (FAILED(hr)) return false;

    ComPtr<IPersistFile> pf;
    hr = link.As(&pf);
    if (FAILED(hr)) return false;

    hr = pf->Load(lnkPath.c_str(), STGM_READ);
    if (FAILED(hr)) return false;

    wchar_t buf[MAX_PATH * 2] = {};
    if (SUCCEEDED(link->GetPath(buf, MAX_PATH * 2, nullptr, SLGP_RAWPATH)) && buf[0] != L'\0') {
        wchar_t expanded[MAX_PATH * 2] = {};
        if (ExpandEnvironmentStringsW(buf, expanded, MAX_PATH * 2) > 0) {
            out.targetPath = expanded;
        } else {
            out.targetPath = buf;
        }
    }

    buf[0] = L'\0';
    if (SUCCEEDED(link->GetArguments(buf, MAX_PATH * 2))) {
        out.arguments = buf;
    }

    buf[0] = L'\0';
    if (SUCCEEDED(link->GetWorkingDirectory(buf, MAX_PATH * 2))) {
        out.workingDir = buf;
    }

    buf[0] = L'\0';
    int iconIdx = 0;
    if (SUCCEEDED(link->GetIconLocation(buf, MAX_PATH * 2, &iconIdx)) && buf[0] != L'\0') {
        out.iconPath = buf;
        out.iconIndex = iconIdx;
    }

    return !out.targetPath.empty();
}

std::wstring GetProcessImagePath(DWORD pid) {
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD size = MAX_PATH * 2;
    std::wstring result;
    if (QueryFullProcessImageNameW(proc, 0, buf, &size)) {
        result.assign(buf, size);
    }
    CloseHandle(proc);
    return result;
}

bool FileExists(const std::wstring& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(path.c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD bytes = 0;
    bool exists = (RegQueryValueExW(hKey, L"LiteDock", nullptr, &type, nullptr, &bytes) == ERROR_SUCCESS &&
                   (type == REG_SZ || type == REG_EXPAND_SZ) && bytes > 2);
    RegCloseKey(hKey);
    return exists;
}

bool SetAutoStartEnabled(bool enabled) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    bool ok = false;
    if (enabled) {
        wchar_t exePath[MAX_PATH] = {};
        DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        if (len > 0 && len < MAX_PATH) {
            std::wstring cmd = L"\"" + std::wstring(exePath, len) + L"\"";
            DWORD bytes = static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t));
            ok = (RegSetValueExW(hKey, L"LiteDock", 0, REG_SZ,
                                 reinterpret_cast<const BYTE*>(cmd.c_str()), bytes) == ERROR_SUCCESS);
        }
    } else {
        LONG res = RegDeleteValueW(hKey, L"LiteDock");
        ok = (res == ERROR_SUCCESS || res == ERROR_FILE_NOT_FOUND);
    }
    RegCloseKey(hKey);
    return ok;
}

bool IsChromeExePath(const std::wstring& normalizedExeLower) {
    constexpr wchar_t kSuffix[] = L"\\chrome.exe";
    const size_t sufLen = (sizeof(kSuffix) / sizeof(wchar_t)) - 1;
    return normalizedExeLower.size() >= sufLen &&
           normalizedExeLower.compare(normalizedExeLower.size() - sufLen, sufLen, kSuffix) == 0;
}

std::vector<ChromeProfileInfo> QueryChromeProfiles() {
    static std::vector<ChromeProfileInfo> cached;
    static FILETIME cachedMtime = {};
    static ULONGLONG cachedSize = 0;
    static bool hasChecked = false;

    wchar_t userDataBuf[MAX_PATH * 2] = {};
    if (ExpandEnvironmentStringsW(L"%LOCALAPPDATA%\\Google\\Chrome\\User Data", userDataBuf, MAX_PATH * 2) == 0) {
        return {};
    }
    std::wstring userDataDir(userDataBuf);
    std::wstring localStatePath = userDataDir + L"\\Local State";

    WIN32_FILE_ATTRIBUTE_DATA fad = {};
    if (!GetFileAttributesExW(localStatePath.c_str(), GetFileExInfoStandard, &fad)) {
        cached.clear();
        hasChecked = false;
        return {};
    }
    ULONGLONG fileSize = (static_cast<ULONGLONG>(fad.nFileSizeHigh) << 32) | fad.nFileSizeLow;
    if (hasChecked &&
        fad.ftLastWriteTime.dwLowDateTime == cachedMtime.dwLowDateTime &&
        fad.ftLastWriteTime.dwHighDateTime == cachedMtime.dwHighDateTime &&
        fileSize == cachedSize) {
        return cached;
    }

    std::ifstream ifs(localStatePath, std::ios::binary);
    if (!ifs) return cached;
    std::ostringstream ss;
    ss << ifs.rdbuf();

    JsonValue root;
    if (!JsonValue::Parse(ss.str(), root) || !root.IsObject()) {
        // Do not advance cachedMtime/cachedSize on transient read/parse failure (e.g. Chrome mid-write)
        return cached;
    }

    hasChecked = true;
    cachedMtime = fad.ftLastWriteTime;
    cachedSize = fileSize;

    const JsonValue* profileObj = root.Find("profile");
    if (!profileObj || !profileObj->IsObject()) {
        cached.clear();
        return {};
    }
    const JsonValue* infoCache = profileObj->Find("info_cache");
    if (!infoCache || !infoCache->IsObject()) {
        cached.clear();
        return {};
    }

    std::unordered_map<std::wstring, ChromeProfileInfo> byDir;
    for (const auto& [dirUtf8, val] : infoCache->AsObject()) {
        if (!val.IsObject()) continue;
        std::wstring dirW = Utf8ToWide(dirUtf8);
        std::wstring dirLower = ToLower(dirW);
        if (dirLower == L"system profile" || dirLower == L"guest profile") continue;

        ChromeProfileInfo info;
        info.directory = dirW;
        if (auto* nameVal = val.Find("name"); nameVal && nameVal->IsString() && !nameVal->AsString().empty()) {
            info.displayName = Utf8ToWide(nameVal->AsString());
        } else {
            info.displayName = dirW;
        }
        std::wstring icoPath = userDataDir + L"\\" + dirW + L"\\Google Profile.ico";
        if (FileExists(icoPath)) {
            info.iconPath = icoPath;
        }
        byDir[dirW] = std::move(info);
    }

    std::vector<ChromeProfileInfo> result;
    result.reserve(byDir.size());

    // Preserve Chrome's configured profile order when available
    if (const JsonValue* orderArr = profileObj->Find("profiles_order"); orderArr && orderArr->IsArray()) {
        for (const auto& entry : orderArr->AsArray()) {
            if (!entry.IsString()) continue;
            std::wstring key = Utf8ToWide(entry.AsString());
            auto it = byDir.find(key);
            if (it != byDir.end()) {
                result.push_back(std::move(it->second));
                byDir.erase(it);
            }
        }
    }
    for (auto& [k, v] : byDir) {
        result.push_back(std::move(v));
    }

    cached = result;
    return cached;
}

} // namespace litedock
