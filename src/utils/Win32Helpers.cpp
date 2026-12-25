#include "utils/Win32Helpers.h"
#include "utils/SimpleJson.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <taskschd.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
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

namespace {

constexpr wchar_t kAutoStartTaskName[] = L"LiteDock";

struct ScopedBstr {
    BSTR value = nullptr;
    explicit ScopedBstr(const wchar_t* s) : value(s ? SysAllocString(s) : nullptr) {}
    explicit ScopedBstr(const std::wstring& s) : value(SysAllocStringLen(s.data(), static_cast<UINT>(s.size()))) {}
    ~ScopedBstr() {
        if (value) SysFreeString(value);
    }
    ScopedBstr(const ScopedBstr&) = delete;
    ScopedBstr& operator=(const ScopedBstr&) = delete;
};

VARIANT EmptyVariant() {
    VARIANT v;
    VariantInit(&v);
    return v;
}

std::wstring GetCurrentUserAccountName() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return {};
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    if (size == 0) {
        CloseHandle(token);
        return {};
    }
    std::vector<BYTE> buf(size);
    std::wstring result;
    if (GetTokenInformation(token, TokenUser, buf.data(), size, &size)) {
        auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
        wchar_t name[256] = {};
        wchar_t domain[256] = {};
        DWORD nameLen = 256;
        DWORD domainLen = 256;
        SID_NAME_USE use = SidTypeUnknown;
        if (LookupAccountSidW(nullptr, tu->User.Sid, name, &nameLen, domain, &domainLen, &use)) {
            if (domainLen > 0 && domain[0] != L'\0') {
                result = std::wstring(domain) + L"\\" + std::wstring(name);
            } else {
                result = name;
            }
        }
    }
    CloseHandle(token);
    return result;
}

bool IsLegacyRunKeyEnabled() {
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

void RemoveLegacyRunKey() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &hKey) == ERROR_SUCCESS) {
        RegDeleteValueW(hKey, L"LiteDock");
        RegCloseKey(hKey);
    }
}

LONG WINAPI SilentPickerCrashHandler(EXCEPTION_POINTERS*) {
    TerminateProcess(GetCurrentProcess(), 2);
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

bool IsLegacyAutoStartEnabled() {
    return IsLegacyRunKeyEnabled();
}

bool IsAutoStartTaskEnabled() {
    ComPtr<ITaskService> service;
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service));
    if (FAILED(hr) || !service) return false;

    VARIANT empty = EmptyVariant();
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) return false;

    ComPtr<ITaskFolder> rootFolder;
    ScopedBstr rootPath(L"\\");
    hr = service->GetFolder(rootPath.value, &rootFolder);
    if (FAILED(hr) || !rootFolder) return false;

    ComPtr<IRegisteredTask> task;
    ScopedBstr taskName(kAutoStartTaskName);
    hr = rootFolder->GetTask(taskName.value, &task);
    if (FAILED(hr) || !task) return false;

    VARIANT_BOOL enabled = VARIANT_FALSE;
    if (SUCCEEDED(task->get_Enabled(&enabled))) {
        return enabled == VARIANT_TRUE;
    }
    return true;
}

bool IsProcessElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev = {};
    DWORD retLen = 0;
    bool elevated = false;
    if (GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &retLen)) {
        elevated = (elev.TokenIsElevated != 0);
    }
    CloseHandle(token);
    return elevated;
}

bool RestartAsAdmin() {
    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;

    std::wstring params = L"--wait-pid " + std::to_wstring(GetCurrentProcessId());
    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = params.c_str();
    sei.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&sei) != FALSE;
}

bool SetAutoStartTaskDirect(bool enabled) {
    ComPtr<ITaskService> service;
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service));
    if (FAILED(hr) || !service) return false;

    VARIANT empty = EmptyVariant();
    hr = service->Connect(empty, empty, empty, empty);
    if (FAILED(hr)) return false;

    ComPtr<ITaskFolder> rootFolder;
    ScopedBstr rootPath(L"\\");
    hr = service->GetFolder(rootPath.value, &rootFolder);
    if (FAILED(hr) || !rootFolder) return false;

    ScopedBstr taskName(kAutoStartTaskName);
    if (!enabled) {
        RemoveLegacyRunKey();
        hr = rootFolder->DeleteTask(taskName.value, 0);
        return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
               hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND);
    }

    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;
    std::wstring exeDir = GetExeDirectory();

    ComPtr<ITaskDefinition> taskDef;
    hr = service->NewTask(0, &taskDef);
    if (FAILED(hr) || !taskDef) return false;

    ComPtr<IRegistrationInfo> regInfo;
    if (SUCCEEDED(taskDef->get_RegistrationInfo(&regInfo)) && regInfo) {
        ScopedBstr desc(L"LiteDock elevated logon auto-start (no UAC prompt)");
        regInfo->put_Description(desc.value);
    }

    ComPtr<IPrincipal> principal;
    if (FAILED(taskDef->get_Principal(&principal)) || !principal) return false;
    principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
    principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
    std::wstring userAcct = GetCurrentUserAccountName();
    if (!userAcct.empty()) {
        ScopedBstr userBstr(userAcct);
        principal->put_UserId(userBstr.value);
    }

    ComPtr<ITaskSettings> settings;
    if (SUCCEEDED(taskDef->get_Settings(&settings)) && settings) {
        settings->put_StartWhenAvailable(VARIANT_TRUE);
        settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
        settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
        settings->put_AllowHardTerminate(VARIANT_FALSE);
        settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
        ScopedBstr noLimit(L"PT0S");
        settings->put_ExecutionTimeLimit(noLimit.value);
    }

    ComPtr<ITriggerCollection> triggers;
    if (FAILED(taskDef->get_Triggers(&triggers)) || !triggers) return false;
    ComPtr<ITrigger> trigger;
    if (FAILED(triggers->Create(TASK_TRIGGER_LOGON, &trigger)) || !trigger) return false;
    ComPtr<ILogonTrigger> logonTrigger;
    if (SUCCEEDED(trigger.As(&logonTrigger)) && logonTrigger) {
        ScopedBstr trigId(L"LiteDockLogonTrigger");
        logonTrigger->put_Id(trigId.value);
        if (!userAcct.empty()) {
            ScopedBstr userBstr(userAcct);
            logonTrigger->put_UserId(userBstr.value);
        }
        logonTrigger->put_Enabled(VARIANT_TRUE);
    }

    ComPtr<IActionCollection> actions;
    if (FAILED(taskDef->get_Actions(&actions)) || !actions) return false;
    ComPtr<IAction> action;
    if (FAILED(actions->Create(TASK_ACTION_EXEC, &action)) || !action) return false;
    ComPtr<IExecAction> execAction;
    if (FAILED(action.As(&execAction)) || !execAction) return false;
    ScopedBstr pathBstr(exePath);
    ScopedBstr dirBstr(exeDir);
    execAction->put_Path(pathBstr.value);
    execAction->put_WorkingDirectory(dirBstr.value);

    ComPtr<IRegisteredTask> registeredTask;
    hr = rootFolder->RegisterTaskDefinition(
        taskName.value,
        taskDef.Get(),
        TASK_CREATE_OR_UPDATE,
        empty,
        empty,
        TASK_LOGON_INTERACTIVE_TOKEN,
        empty,
        &registeredTask);
    if (FAILED(hr)) return false;

    // Clean up legacy HKCU Run entry so LiteDock does not launch twice at logon
    RemoveLegacyRunKey();
    return true;
}

bool IsAutoStartEnabled() {
    return IsAutoStartTaskEnabled() || IsLegacyRunKeyEnabled();
}

bool SetAutoStartEnabled(bool enabled) {
    if (IsProcessElevated()) {
        return SetAutoStartTaskDirect(enabled);
    }

    if (!enabled) {
        RemoveLegacyRunKey();
        if (!IsAutoStartTaskEnabled()) {
            return true;
        }
    }

    // Delegate elevated Task Scheduler registration/deletion to a brief elevated helper invocation
    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = exePath;
    sei.lpParameters = enabled ? L"--set-autostart-on" : L"--set-autostart-off";
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei)) {
        return false;
    }

    DWORD exitCode = 1;
    if (sei.hProcess) {
        WaitForSingleObject(sei.hProcess, 15000);
        GetExitCodeProcess(sei.hProcess, &exitCode);
        CloseHandle(sei.hProcess);
    }
    if (exitCode == 0) {
        RemoveLegacyRunKey();
    }
    return exitCode == 0;
}

int RunFilePickerHelper(FilePickerMode mode) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    SetUnhandledExceptionFilter(SilentPickerCrashHandler);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    std::vector<std::wstring> selected;
    if (mode == FilePickerMode::AppsMulti) {
        std::vector<wchar_t> fileBuf(16384, L'\0');
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = nullptr;
        ofn.lpstrFilter = L"应用程序与快捷方式 (*.exe;*.lnk)\0*.exe;*.lnk\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf.data();
        ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
        ofn.lpstrTitle = L"选择要添加到 LiteDock 的应用或快捷方式";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT |
                    OFN_EXPLORER | OFN_NODEREFERENCELINKS | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn)) {
            const wchar_t* p = fileBuf.data();
            std::wstring first(p);
            p += first.size() + 1;
            if (*p == L'\0') {
                if (!first.empty()) selected.push_back(std::move(first));
            } else {
                while (*p != L'\0') {
                    std::wstring name(p);
                    p += name.size() + 1;
                    std::wstring full = first;
                    if (!full.empty() && full.back() != L'\\' && full.back() != L'/') full += L'\\';
                    full += name;
                    selected.push_back(std::move(full));
                }
            }
        }
    } else {
        std::vector<wchar_t> fileBuf(4096, L'\0');
        OPENFILENAMEW ofn = {};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = nullptr;
        ofn.lpstrFilter = L"图标与图片 (*.png;*.ico;*.bmp;*.jpg;*.jpeg)\0*.png;*.ico;*.bmp;*.jpg;*.jpeg\0程序与图标库 (*.exe;*.dll)\0*.exe;*.dll\0所有文件 (*.*)\0*.*\0";
        ofn.lpstrFile = fileBuf.data();
        ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
        ofn.lpstrTitle = L"选择自定义图标";
        ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;
        if (GetOpenFileNameW(&ofn) && fileBuf[0] != L'\0') {
            selected.emplace_back(fileBuf.data());
        }
    }

    UINT exitCode = selected.empty() ? 1u : 0u;
    if (!selected.empty()) {
        std::string payload;
        for (const auto& path : selected) {
            payload += WideToUtf8(path);
            payload.push_back('\n');
        }
        HANDLE hOut = GetStdHandle(STD_OUTPUT_HANDLE);
        if (hOut && hOut != INVALID_HANDLE_VALUE) {
            size_t total = 0;
            while (total < payload.size()) {
                DWORD written = 0;
                if (!WriteFile(hOut, payload.data() + total,
                               static_cast<DWORD>(payload.size() - total), &written, nullptr) || written == 0) {
                    break;
                }
                total += written;
            }
            FlushFileBuffers(hOut);
            CloseHandle(hOut);
        }
    }

    // Terminate throwaway picker immediately so buggy third-party Shell Extensions (e.g. Sogou biz_shellext64.dll)
    // cannot crash during DLL_PROCESS_DETACH / COM teardown.
    TerminateProcess(GetCurrentProcess(), exitCode);
    return static_cast<int>(exitCode);
}

bool ShowIsolatedFilePicker(FilePickerMode mode, std::vector<std::wstring>& outPaths) {
    outPaths.clear();

    static std::atomic<bool> s_pickerActive{false};
    bool expected = false;
    if (!s_pickerActive.compare_exchange_strong(expected, true)) {
        return false;
    }
    struct PickerGuard {
        std::atomic<bool>& flag;
        ~PickerGuard() { flag.store(false); }
    } guard{s_pickerActive};

    wchar_t exePath[MAX_PATH] = {};
    DWORD len = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (len == 0 || len >= MAX_PATH) return false;

    SECURITY_ATTRIBUTES sa = {};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hRead = nullptr;
    HANDLE hWrite = nullptr;
    if (!CreatePipe(&hRead, &hWrite, &sa, 65536)) {
        return false;
    }
    SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si = {};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = hWrite;
    si.hStdInput = nullptr;
    si.hStdError = nullptr;

    std::wstring cmdLine = L"\"" + std::wstring(exePath, len) + L"\" " +
                           (mode == FilePickerMode::AppsMulti ? L"--pick-apps" : L"--pick-icon");
    std::vector<wchar_t> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi = {};
    BOOL ok = CreateProcessW(
        exePath,
        cmdBuf.data(),
        nullptr,
        nullptr,
        TRUE,
        0,
        nullptr,
        nullptr,
        &si,
        &pi);
    CloseHandle(hWrite);

    if (!ok) {
        CloseHandle(hRead);
        return false;
    }

    std::string rawOut;
    auto drainPipe = [&]() {
        DWORD avail = 0;
        while (PeekNamedPipe(hRead, nullptr, 0, nullptr, &avail, nullptr) && avail > 0) {
            char buf[2048];
            DWORD toRead = (avail < sizeof(buf)) ? avail : static_cast<DWORD>(sizeof(buf));
            DWORD got = 0;
            if (!ReadFile(hRead, buf, toRead, &got, nullptr) || got == 0) break;
            rawOut.append(buf, got);
        }
    };

    bool quitRequested = false;
    int quitCode = 0;
    for (;;) {
        drainPipe();
        DWORD w = MsgWaitForMultipleObjects(1, &pi.hProcess, FALSE, 40, QS_ALLINPUT);
        if (w == WAIT_OBJECT_0 || w == WAIT_FAILED) {
            break;
        }
        if (w == WAIT_OBJECT_0 + 1) {
            MSG msg = {};
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    quitRequested = true;
                    quitCode = static_cast<int>(msg.wParam);
                    TerminateProcess(pi.hProcess, 1);
                    WaitForSingleObject(pi.hProcess, 1000);
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (quitRequested) break;
        }
    }

    // Drain any remaining buffered bytes after normal child exit
    if (!quitRequested) {
        for (;;) {
            char buf[2048];
            DWORD got = 0;
            if (!ReadFile(hRead, buf, sizeof(buf), &got, nullptr) || got == 0) break;
            rawOut.append(buf, got);
        }
    }

    DWORD exitCode = 1;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(hRead);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);

    if (quitRequested) {
        PostQuitMessage(quitCode);
        return false;
    }
    if (exitCode != 0 || rawOut.empty()) {
        return false;
    }

    size_t start = 0;
    while (start < rawOut.size()) {
        size_t nl = rawOut.find('\n', start);
        if (nl == std::string::npos) nl = rawOut.size();
        std::string line = rawOut.substr(start, nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!line.empty()) {
            std::wstring wp = Utf8ToWide(line);
            if (!wp.empty()) outPaths.push_back(std::move(wp));
        }
        start = nl + 1;
    }
    return !outPaths.empty();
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
