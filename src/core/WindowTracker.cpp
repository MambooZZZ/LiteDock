#include "core/WindowTracker.h"
#include "utils/Win32Helpers.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdlib>
#include <unordered_map>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace litedock {

WindowTracker* WindowTracker::s_instance_ = nullptr;

namespace {

bool IsWindowCloaked(HWND hwnd) {
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        return cloaked != 0;
    }
    return false;
}

bool IsIgnoredSystemClass(HWND hwnd) {
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) <= 0) return true;
    std::wstring name(cls);
    return name == L"Progman" ||
           name == L"WorkerW" ||
           name == L"Shell_TrayWnd" ||
           name == L"Shell_SecondaryTrayWnd" ||
           name == L"Windows.UI.Core.CoreWindow" ||
           name == L"Windows.UI.Input.InputSite.WindowClass" ||
           name == L"Shell_InputSwitchTopLevelWindow" ||
           name == L"EdgeUiInputTopWndClass" ||
           name == L"TopLevelWindowForOverflowXamlIsland" ||
           name == L"LiteDockWindowClass" ||
           name == L"LiteDockEdgeTriggerClass" ||
           name == L"LiteDockWindowPreviewClass" ||
           name == L"LiteDockPreviewClass" ||
           name == L"LiteDockSettingsWindowClass";
}

HWND FindDesktopShellHost() {
    HWND progman = FindWindowW(L"Progman", nullptr);
    if (progman && FindWindowExW(progman, nullptr, L"SHELLDLL_DefView", nullptr)) {
        return progman;
    }
    HWND worker = nullptr;
    EnumWindows([](HWND h, LPARAM lParam) -> BOOL {
        wchar_t cls[32] = {};
        if (GetClassNameW(h, cls, 32) > 0 && wcscmp(cls, L"WorkerW") == 0) {
            if (FindWindowExW(h, nullptr, L"SHELLDLL_DefView", nullptr)) {
                *reinterpret_cast<HWND*>(lParam) = h;
                return FALSE;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&worker));
    return worker ? worker : progman;
}

bool GetEffectiveWindowRect(HWND hwnd, RECT& outRect) {
    RECT ext = {};
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &ext, sizeof(ext))) &&
        (ext.right - ext.left) > 0 && (ext.bottom - ext.top) > 0) {
        outRect = ext;
        return true;
    }
    return GetWindowRect(hwnd, &outRect) != FALSE;
}

bool IsInvisibleAlphaLayeredWindow(HWND hwnd, LONG_PTR exStyle) {
    if (!(exStyle & WS_EX_LAYERED)) return false;
    BYTE alpha = 255;
    DWORD flags = 0;
    if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags)) {
        if ((flags & LWA_ALPHA) && alpha == 0) {
            return true;
        }
    }
    return false;
}

std::wstring QueryProcessAumid(DWORD pid) {
    using GetAumidFn = LONG(WINAPI*)(HANDLE, UINT32*, PWSTR);
    static auto fn = reinterpret_cast<GetAumidFn>(
        GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetApplicationUserModelId"));
    if (!fn || pid == 0) return {};

    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return {};

    UINT32 len = 256;
    wchar_t buf[256] = {};
    std::wstring result;
    if (fn(proc, &len, buf) == ERROR_SUCCESS && buf[0] != L'\0') {
        result.assign(buf);
    }
    CloseHandle(proc);
    return result;
}

struct WindowShellProps {
    std::wstring aumid;
    std::wstring relaunchIconPath;
    std::wstring relaunchDisplayName;
    std::wstring relaunchCommand;
};

std::wstring CleanIconResourcePath(std::wstring raw) {
    if (raw.empty()) return {};
    // Strip surrounding quotes if present
    if (raw.size() >= 2 && raw.front() == L'"' && raw.back() == L'"') {
        raw = raw.substr(1, raw.size() - 2);
    }
    // Strip trailing ",0" / ",-101" icon resource index when pointing to an image/.ico file
    size_t comma = raw.rfind(L',');
    if (comma != std::wstring::npos) {
        std::wstring candidate = raw.substr(0, comma);
        if (FileExists(candidate)) {
            return candidate;
        }
    }
    return FileExists(raw) ? raw : std::wstring{};
}

std::wstring ExtractProfileDirFromCommand(const std::wstring& cmd) {
    if (cmd.empty()) return {};
    std::wstring lower = ToLower(cmd);
    const std::wstring flag = L"--profile-directory=";
    size_t pos = lower.find(flag);
    if (pos == std::wstring::npos) return {};
    pos += flag.size();
    if (pos >= cmd.size()) return {};
    if (cmd[pos] == L'"') {
        size_t end = cmd.find(L'"', pos + 1);
        if (end != std::wstring::npos && end > pos + 1) {
            return cmd.substr(pos + 1, end - pos - 1);
        }
    } else {
        size_t end = cmd.find(L' ', pos);
        return (end == std::wstring::npos) ? cmd.substr(pos) : cmd.substr(pos, end - pos);
    }
    return {};
}

std::wstring StripSpacesLower(const std::wstring& s) {
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t ch : s) {
        if (ch != L' ') out.push_back(static_cast<wchar_t>(towlower(ch)));
    }
    return out;
}

// Reads PKEY_AppUserModel_* directly from the window's Shell Property Store.
// Works reliably for Win11 UWP/MSIX apps (even minimized) and Chrome multi-profile windows.
WindowShellProps QueryWindowShellProps(HWND hwnd) {
    WindowShellProps props;
    if (!hwnd) return props;
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) || !store) {
        return props;
    }

    auto readStr = [&](const PROPERTYKEY& key) -> std::wstring {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        std::wstring out;
        if (SUCCEEDED(store->GetValue(key, &pv))) {
            if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0] != L'\0') {
                out.assign(pv.pwszVal);
            }
            PropVariantClear(&pv);
        }
        return out;
    };

    props.aumid = readStr(PKEY_AppUserModel_ID);
    props.relaunchIconPath = CleanIconResourcePath(readStr(PKEY_AppUserModel_RelaunchIconResource));
    std::wstring disp = readStr(PKEY_AppUserModel_RelaunchDisplayNameResource);
    if (!disp.empty() && disp.front() != L'@') {
        props.relaunchDisplayName = std::move(disp);
    }
    props.relaunchCommand = readStr(PKEY_AppUserModel_RelaunchCommand);
    return props;
}

// When a UWP window is minimized, Windows temporarily detaches its CoreWindow to top-level with the same title.
DWORD FindDetachedCoreWindowPid(HWND frameHwnd, DWORD framePid) {
    wchar_t targetTitle[128] = {};
    if (GetWindowTextW(frameHwnd, targetTitle, 128) <= 0) return 0;

    struct Ctx {
        std::wstring title;
        DWORD framePid;
        DWORD realPid = 0;
    } ctx{targetTitle, framePid, 0};

    EnumWindows([](HWND h, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lParam);
        wchar_t cls[64] = {};
        if (GetClassNameW(h, cls, 64) <= 0 || wcscmp(cls, L"Windows.UI.Core.CoreWindow") != 0) {
            return TRUE;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid == 0 || pid == c->framePid) return TRUE;

        wchar_t title[128] = {};
        if (GetWindowTextW(h, title, 128) > 0 && c->title == title) {
            c->realPid = pid;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.realPid;
}

// For ApplicationFrameHost-hosted UWP windows (Settings, Calculator, Store, etc.),
// locate the real hosted CoreWindow child to recover the actual app PID.
DWORD FindHostedUwpPid(HWND frameHwnd, DWORD framePid) {
    struct Ctx {
        DWORD framePid;
        DWORD realPid = 0;
    } ctx{framePid, 0};

    EnumChildWindows(frameHwnd, [](HWND child, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lParam);
        DWORD childPid = 0;
        GetWindowThreadProcessId(child, &childPid);
        if (childPid != 0 && childPid != c->framePid) {
            c->realPid = childPid;
            return FALSE;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.realPid;
}

// Computes a fast visual hash of a window's explicit icon (if any) so distinct sub-windows
// sharing the same exe/Qt class (e.g. image viewer vs main chat window) can be distinguished.
uint64_t ComputeWindowIconHash(HWND hwnd) {
    HICON hIcon = nullptr;
    DWORD_PTR res = 0;
    if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_SMALL2, 0, SMTO_ABORTIFHUNG, 30, &res) && res) {
        hIcon = reinterpret_cast<HICON>(res);
    } else if (SendMessageTimeoutW(hwnd, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG, 30, &res) && res) {
        hIcon = reinterpret_cast<HICON>(res);
    }
    if (!hIcon) return 0;

    ICONINFO ii = {};
    if (!GetIconInfo(hIcon, &ii)) return 0;

    uint64_t hash = 14695981039346656037ULL;
    HBITMAP bmp = ii.hbmColor ? ii.hbmColor : ii.hbmMask;
    if (bmp) {
        BITMAP bm = {};
        if (GetObjectW(bmp, sizeof(bm), &bm) > 0 && bm.bmWidth > 0 && bm.bmHeight != 0) {
            const int srcW = bm.bmWidth;
            const int srcH = std::abs(bm.bmHeight);
            if (srcW <= 512 && srcH <= 512) {
                BITMAPINFO bi = {};
                bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                bi.bmiHeader.biWidth = srcW;
                bi.bmiHeader.biHeight = -srcH;
                bi.bmiHeader.biPlanes = 1;
                bi.bmiHeader.biBitCount = 32;
                bi.bmiHeader.biCompression = BI_RGB;

                // Always allocate full source dimensions so GetDIBits can never overflow the buffer
                std::vector<uint32_t> pixels(static_cast<size_t>(srcW) * static_cast<size_t>(srcH), 0);
                HDC hdc = GetDC(nullptr);
                if (hdc && GetDIBits(hdc, bmp, 0, static_cast<UINT>(srcH), pixels.data(), &bi, DIB_RGB_COLORS) > 0) {
                    const int stepX = std::max(1, srcW / 16);
                    const int stepY = std::max(1, srcH / 16);
                    for (int y = 0; y < srcH; y += stepY) {
                        for (int x = 0; x < srcW; x += stepX) {
                            hash ^= static_cast<uint64_t>(pixels[static_cast<size_t>(y) * srcW + x]);
                            hash *= 1099511628211ULL;
                        }
                    }
                }
                if (hdc) ReleaseDC(nullptr, hdc);
            }
        }
    }
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    return hash;
}

bool IsMultiWindowChatApp(const std::wstring& exeLower) {
    return exeLower.find(L"\\weixin.exe") != std::wstring::npos ||
           exeLower.find(L"\\wechat.exe") != std::wstring::npos ||
           exeLower.find(L"\\qq.exe") != std::wstring::npos;
}

bool IsMainChatWindowTitle(const std::wstring& exeLower, const std::wstring& title) {
    if (exeLower.find(L"\\weixin.exe") != std::wstring::npos ||
        exeLower.find(L"\\wechat.exe") != std::wstring::npos) {
        return title == L"微信" || title == L"WeChat" || title == L"Weixin";
    }
    if (exeLower.find(L"\\qq.exe") != std::wstring::npos) {
        return title == L"QQ";
    }
    return true;
}

std::wstring ExtractNiceLabel(const std::wstring& exePath, HWND hwnd) {
    if (!exePath.empty()) {
        const wchar_t* file = PathFindFileNameW(exePath.c_str());
        if (file && *file) {
            std::wstring name(file);
            size_t dot = name.rfind(L'.');
            if (dot != std::wstring::npos) name.resize(dot);
            if (!name.empty()) {
                name[0] = static_cast<wchar_t>(towupper(name[0]));
                return name;
            }
        }
    }
    wchar_t title[128] = {};
    if (GetWindowTextW(hwnd, title, 128) > 0) return title;
    return L"App";
}

} // namespace

WindowTracker::~WindowTracker() {
    Stop();
}

bool WindowTracker::Start(HWND dockHwnd, ChangeCallback onChange) {
    Stop();
    dockHwnd_ = dockHwnd;
    onChange_ = std::move(onChange);
    s_instance_ = this;

    auto addHook = [&](DWORD minEvt, DWORD maxEvt) {
        HWINEVENTHOOK h = SetWinEventHook(
            minEvt, maxEvt, nullptr, WinEventProc, 0, 0,
            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (h) hooks_.push_back(h);
    };

    // Event-driven only: zero polling!
    addHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND);
    addHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND);
    addHook(EVENT_OBJECT_CREATE, EVENT_OBJECT_HIDE);
    addHook(EVENT_OBJECT_REORDER, EVENT_OBJECT_REORDER);
    addHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE);
    addHook(EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED);

    return !hooks_.empty();
}

void WindowTracker::Stop() {
    for (HWINEVENTHOOK h : hooks_) {
        if (h) UnhookWinEvent(h);
    }
    hooks_.clear();
    if (s_instance_ == this) {
        s_instance_ = nullptr;
    }
    dockHwnd_ = nullptr;
    onChange_ = nullptr;
}

void CALLBACK WindowTracker::WinEventProc(
    HWINEVENTHOOK, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (!s_instance_ || !s_instance_->onChange_) return;
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;

    // Filter out noisy child window location/reorder changes; only top-level windows matter
    if (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_REORDER) {
        if (GetAncestor(hwnd, GA_ROOT) != hwnd) return;
        LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
        if (!(style & WS_VISIBLE)) return;
    }

    s_instance_->onChange_();
}

bool WindowTracker::IsUserAppWindow(HWND hwnd, HWND ignoreDockHwnd) {
    if (!hwnd || hwnd == ignoreDockHwnd) return false;
    if (!IsWindowVisible(hwnd)) return false;
    if (IsIgnoredSystemClass(hwnd)) return false;
    if (IsWindowCloaked(hwnd)) return false;

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return false;

    // Exclude owned popup windows unless explicitly WS_EX_APPWINDOW
    if (GetWindow(hwnd, GW_OWNER) != nullptr && !(exStyle & WS_EX_APPWINDOW)) {
        return false;
    }

    // Must have non-empty title or be a known app window
    if (GetWindowTextLengthW(hwnd) == 0) return false;

    // Exclude tiny hidden helper frames (unless minimized, which has iconic rect)
    if (!IsIconic(hwnd)) {
        RECT rc = {};
        if (!GetWindowRect(hwnd, &rc)) return false;
        if ((rc.right - rc.left) < 40 || (rc.bottom - rc.top) < 40) return false;
    }

    return true;
}

std::vector<RunningAppGroup> WindowTracker::QueryRunningGroups() const {
    struct EnumCtx {
        HWND dockHwnd;
        std::vector<RunningAppGroup> groups;
        std::unordered_map<std::wstring, size_t> indexByKey;
    } ctx{dockHwnd_, {}, {}};

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<EnumCtx*>(lParam);
        if (!IsUserAppWindow(hwnd, c->dockHwnd)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid == 0 || pid == GetCurrentProcessId()) return TRUE;

        std::wstring exe = GetProcessImagePath(pid);
        std::wstring exeLower = NormalizePathLower(exe);
        WindowShellProps shellProps = QueryWindowShellProps(hwnd);
        std::wstring aumid = shellProps.aumid;

        // Penetrate ApplicationFrameHost.exe to get the real UWP app process & AUMID (e.g. Win11 Settings)
        if (exeLower.find(L"applicationframehost.exe") != std::wstring::npos) {
            DWORD realPid = FindHostedUwpPid(hwnd, pid);
            if (realPid == 0) {
                realPid = FindDetachedCoreWindowPid(hwnd, pid);
            }
            if (realPid != 0) {
                if (aumid.empty()) aumid = QueryProcessAumid(realPid);
                std::wstring realExe = GetProcessImagePath(realPid);
                if (!realExe.empty()) {
                    exe = realExe;
                    exeLower = NormalizePathLower(realExe);
                }
            }
        } else if (aumid.empty()) {
            // Also check packaged Win32 apps (Win11 Notepad, Terminal, Paint, Snipping Tool, etc.)
            aumid = QueryProcessAumid(pid);
        }

        // Ignore Nexus itself so testing side-by-side stays clean
        if (exeLower.find(L"\\winstep\\nexus.exe") != std::wstring::npos) {
            return TRUE;
        }

        std::wstring groupKey;
        bool isAuxWindow = false;
        bool isBrowserProfile = false;
        std::wstring profileIconPath;
        std::wstring profileLaunchArgs;
        std::wstring profileLabel;
        wchar_t winTitleBuf[128] = {};
        GetWindowTextW(hwnd, winTitleBuf, 128);
        std::wstring winTitle(winTitleBuf);

        // Multi-profile Chrome detection: separate each user profile with its avatar-badged icon
        if (IsChromeExePath(exeLower)) {
            std::wstring aumidLower = ToLower(aumid);
            bool isProfilePicker = (aumidLower.find(L"systemprofile") != std::wstring::npos);
            auto chromeProfiles = QueryChromeProfiles();
            if (!isProfilePicker && chromeProfiles.size() >= 2) {
                isBrowserProfile = true;
                std::wstring profDir = ExtractProfileDirFromCommand(shellProps.relaunchCommand);

                // Match against Chrome's Local State profiles by directory or AUMID suffix (e.g. Chrome.UserData.Profile4)
                const ChromeProfileInfo* matchedProf = nullptr;
                if (!profDir.empty()) {
                    std::wstring profDirLower = ToLower(profDir);
                    for (const auto& cp : chromeProfiles) {
                        if (ToLower(cp.directory) == profDirLower) {
                            matchedProf = &cp;
                            break;
                        }
                    }
                }
                if (!matchedProf && !aumidLower.empty()) {
                    std::wstring aumidCompact = StripSpacesLower(aumidLower);
                    for (const auto& cp : chromeProfiles) {
                        std::wstring dirCompact = StripSpacesLower(cp.directory);
                        if (!dirCompact.empty() && aumidCompact.size() > dirCompact.size() &&
                            aumidCompact[aumidCompact.size() - dirCompact.size() - 1] == L'.' &&
                            aumidCompact.compare(aumidCompact.size() - dirCompact.size(), dirCompact.size(), dirCompact) == 0) {
                            matchedProf = &cp;
                            profDir = cp.directory;
                            break;
                        }
                    }
                }

                if (!shellProps.relaunchIconPath.empty()) {
                    profileIconPath = shellProps.relaunchIconPath;
                } else if (matchedProf && !matchedProf->iconPath.empty()) {
                    profileIconPath = matchedProf->iconPath;
                }

                if (aumidLower.find(L"guestprofile") != std::wstring::npos) {
                    profileLaunchArgs = L"--guest";
                    if (profileLabel.empty()) profileLabel = L"访客 - Chrome";
                } else if (!profDir.empty()) {
                    profileLaunchArgs = L"--profile-directory=\"" + profDir + L"\"";
                }
                if (!shellProps.relaunchDisplayName.empty()) {
                    profileLabel = shellProps.relaunchDisplayName;
                } else if (profileLabel.empty() && matchedProf && !matchedProf->displayName.empty()) {
                    profileLabel = matchedProf->displayName + L" - Chrome";
                }
            }
        }

        if (!aumid.empty()) {
            groupKey = L"aumid:" + ToLower(aumid);
        } else if (!exeLower.empty()) {
            groupKey = exeLower;

            // For IM apps like WeChat 4.x / QQ, separate auxiliary windows (image viewer, video preview,
            // mini-programs, independent article windows) from the main chat window so they get their own Dock icon.
            if (IsMultiWindowChatApp(exeLower) && !IsMainChatWindowTitle(exeLower, winTitle)) {
                isAuxWindow = true;
                uint64_t iconHash = ComputeWindowIconHash(hwnd);
                groupKey += L"#aux#";
                if (iconHash != 0) {
                    groupKey += std::to_wstring(iconHash);
                } else {
                    groupKey += std::to_wstring(reinterpret_cast<uintptr_t>(hwnd));
                }
            }
        } else {
            groupKey = L"pid:" + std::to_wstring(pid);
        }

        // Still fallback to window title if an unresolved ApplicationFrameHost window remains
        if (groupKey.find(L"applicationframehost.exe") != std::wstring::npos) {
            groupKey += L"#" + ToLower(winTitle);
        }

        auto it = c->indexByKey.find(groupKey);
        if (it == c->indexByKey.end()) {
            RunningAppGroup grp;
            grp.groupKey = groupKey;
            grp.exePathLower = exeLower;
            grp.originalExePath = exe;
            grp.aumid = aumid;
            grp.customIconPath = profileIconPath;
            grp.launchArgs = profileLaunchArgs;
            grp.isAuxiliaryWindow = isAuxWindow;
            grp.isBrowserProfile = isBrowserProfile;
            if (!profileLabel.empty()) {
                grp.label = profileLabel;
            } else {
                grp.label = isAuxWindow && !winTitle.empty() ? winTitle : ExtractNiceLabel(exe, hwnd);
            }
            grp.mostRecentWindow = hwnd;
            grp.windows.push_back(hwnd);
            c->indexByKey[groupKey] = c->groups.size();
            c->groups.push_back(std::move(grp));
        } else {
            auto& existing = c->groups[it->second];
            if (existing.customIconPath.empty() && !profileIconPath.empty()) {
                existing.customIconPath = profileIconPath;
            }
            if (existing.launchArgs.empty() && !profileLaunchArgs.empty()) {
                existing.launchArgs = profileLaunchArgs;
            }
            // Prefer a non-minimized window as the primary restore target if the earlier one was minimized
            if (existing.mostRecentWindow && IsIconic(existing.mostRecentWindow) && !IsIconic(hwnd)) {
                existing.mostRecentWindow = hwnd;
            }
            existing.windows.push_back(hwnd);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    // Sort each group's window handles deterministically so 3+ window click-cycling visits every window
    // (A -> B -> C -> A) instead of ping-ponging between the top 2 Z-order windows, and DWM preview cards don't jump!
    for (auto& grp : ctx.groups) {
        if (grp.windows.size() > 1) {
            std::sort(grp.windows.begin(), grp.windows.end(), [](HWND a, HWND b) {
                return reinterpret_cast<uintptr_t>(a) < reinterpret_cast<uintptr_t>(b);
            });
        }
    }

    return ctx.groups;
}

bool WindowTracker::HasMaximizedWindowOnMonitor(HMONITOR monitor) const {
    struct CheckCtx {
        HWND dockHwnd;
        HMONITOR targetMon;
        bool found = false;
    } ctx{dockHwnd_, monitor, false};

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    RECT monRect = {};
    if (monitor && GetMonitorInfoW(monitor, &mi)) {
        monRect = mi.rcMonitor;
    }

    EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<CheckCtx*>(lParam);
        if (!IsUserAppWindow(hwnd, c->dockHwnd)) return TRUE;
        if (IsIconic(hwnd)) return TRUE;

        HMONITOR winMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (c->targetMon && winMon != c->targetMon) return TRUE;

        if (IsZoomed(hwnd)) {
            c->found = true;
            return FALSE;
        }

        // Also detect borderless fullscreen windows covering the entire monitor
        RECT rc = {};
        MONITORINFO m = {};
        m.cbSize = sizeof(m);
        if (GetWindowRect(hwnd, &rc) && GetMonitorInfoW(winMon, &m)) {
            if (rc.left <= m.rcMonitor.left + 2 &&
                rc.top <= m.rcMonitor.top + 2 &&
                rc.right >= m.rcMonitor.right - 2 &&
                rc.bottom >= m.rcMonitor.bottom - 2) {
                c->found = true;
                return FALSE;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

    return ctx.found;
}

bool WindowTracker::IsFullscreenWindowOnMonitor(HWND hwnd, HMONITOR monitor, HWND ignoreDockHwnd) {
    if (!hwnd || hwnd == ignoreDockHwnd) return false;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return false;
    if (IsIgnoredSystemClass(hwnd)) return false;
    if (IsWindowCloaked(hwnd)) return false;

    LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (exStyle & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) return false;
    if (IsInvisibleAlphaLayeredWindow(hwnd, exStyle)) return false;

    HMONITOR winMon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (monitor && winMon != monitor) return false;

    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(winMon, &mi)) return false;

    RECT rc = {};
    if (!GetEffectiveWindowRect(hwnd, rc)) return false;

    constexpr int kTol = 4;
    bool coversMonitor =
        rc.left <= mi.rcMonitor.left + kTol &&
        rc.top <= mi.rcMonitor.top + kTol &&
        rc.right >= mi.rcMonitor.right - kTol &&
        rc.bottom >= mi.rcMonitor.bottom - kTol;
    if (!coversMonitor) return false;

    // Distinguish fullscreen games / borderless fullscreen / F11 / fullscreen video from normal maximized windows:
    // Normal maximized desktop apps have WS_CAPTION AND IsZoomed == TRUE AND are not WS_EX_TOPMOST.
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    bool hasCaption = (style & WS_CAPTION) == WS_CAPTION;
    bool isZoomed = IsZoomed(hwnd) != FALSE;
    bool isTopMost = (exStyle & WS_EX_TOPMOST) != 0;

    if (!hasCaption || !isZoomed || isTopMost) {
        return true;
    }

    // Fallback for exclusive fullscreen DirectX/OpenGL apps that keep WS_CAPTION + WS_MAXIMIZE
    if (hwnd == GetForegroundWindow()) {
        QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
        if (SUCCEEDED(SHQueryUserNotificationState(&quns)) &&
            (quns == QUNS_RUNNING_D3D_FULL_SCREEN || quns == QUNS_BUSY)) {
            return true;
        }
    }

    return false;
}

bool WindowTracker::HasFullscreenAppOnMonitor(HMONITOR monitor) const {
    HWND desktopHost = FindDesktopShellHost();
    HWND fg = GetForegroundWindow();

    // If the user explicitly switched to the desktop (Win+D or clicked wallpaper), do not suppress the Dock.
    if (fg) {
        if (fg == desktopHost) return false;
        wchar_t fgCls[64] = {};
        if (GetClassNameW(fg, fgCls, 64) > 0 &&
            (wcscmp(fgCls, L"Progman") == 0 || wcscmp(fgCls, L"WorkerW") == 0)) {
            return false;
        }
    }

    // 1. Official Windows fullscreen / D3D fullscreen state (scoped to the Dock's monitor)
    QUERY_USER_NOTIFICATION_STATE quns = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&quns))) {
        if (quns == QUNS_RUNNING_D3D_FULL_SCREEN) {
            if (!fg || !monitor || MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == monitor) {
                return true;
            }
        } else if (quns == QUNS_BUSY && fg && !IsIgnoredSystemClass(fg)) {
            HMONITOR fgMon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
            if (!monitor || fgMon == monitor) {
                if (IsFullscreenWindowOnMonitor(fg, monitor, dockHwnd_)) {
                    return true;
                }
            }
        }
    }

    // 2. Direct foreground fullscreen check (catches borderless games even when QUNS lags)
    if (fg && IsFullscreenWindowOnMonitor(fg, monitor, dockHwnd_)) {
        return true;
    }

    // 3. Top-to-bottom Z-order scan on the Dock's monitor.
    //    Handles dual-monitor setups where a borderless game occupies the primary monitor
    //    while the user briefly interacts with a window on a secondary monitor: clicking back
    //    onto the bottom of the primary monitor must still hit the game, never LiteDock.
    for (HWND h = GetTopWindow(nullptr); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
        if (desktopHost && h == desktopHost) {
            // Reached the desktop shell layer; anything behind it (e.g. wallpaper engine) is not a fullscreen app.
            break;
        }
        if (h == dockHwnd_) continue;
        if (!IsWindowVisible(h) || IsIconic(h)) continue;
        if (IsIgnoredSystemClass(h)) continue;
        if (IsWindowCloaked(h)) continue;

        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & (WS_EX_TRANSPARENT | WS_EX_NOACTIVATE)) continue;
        if (IsInvisibleAlphaLayeredWindow(h, ex)) continue;

        HMONITOR winMon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
        if (monitor && winMon != monitor) continue;

        if (IsFullscreenWindowOnMonitor(h, monitor, dockHwnd_)) {
            return true;
        }

        if (ex & WS_EX_TOOLWINDOW) continue;
        // Skip small unfocused topmost widgets/PiP windows so they don't mask a borderless game underneath
        if ((ex & WS_EX_TOPMOST) && h != fg) continue;

        if (IsUserAppWindow(h, dockHwnd_)) {
            // Topmost visible normal app on this monitor is NOT fullscreen (e.g. user Alt+Tabbed out of game)
            return false;
        }
    }

    return false;
}

} // namespace litedock
