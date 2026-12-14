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
           name == L"EdgeUiInputTopWndClass" ||
           name == L"TopLevelWindowForOverflowXamlIsland" ||
           name == L"LiteDockWindowClass" ||
           name == L"LiteDockEdgeTriggerClass";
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

// Reads PKEY_AppUserModel_ID directly from the window's Shell Property Store.
// Works reliably for Win11 UWP/MSIX apps even when minimized (Iconic=True) and CoreWindow is detached.
std::wstring QueryWindowAumid(HWND hwnd) {
    if (!hwnd) return {};
    ComPtr<IPropertyStore> store;
    if (FAILED(SHGetPropertyStoreForWindow(hwnd, IID_PPV_ARGS(&store))) || !store) {
        return {};
    }
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring result;
    if (SUCCEEDED(store->GetValue(PKEY_AppUserModel_ID, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal && pv.pwszVal[0] != L'\0') {
            result.assign(pv.pwszVal);
        }
        PropVariantClear(&pv);
    }
    return result;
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
        std::wstring aumid = QueryWindowAumid(hwnd);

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
        wchar_t winTitleBuf[128] = {};
        GetWindowTextW(hwnd, winTitleBuf, 128);
        std::wstring winTitle(winTitleBuf);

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
            grp.isAuxiliaryWindow = isAuxWindow;
            grp.label = isAuxWindow && !winTitle.empty() ? winTitle : ExtractNiceLabel(exe, hwnd);
            grp.windows.push_back(hwnd);
            c->indexByKey[groupKey] = c->groups.size();
            c->groups.push_back(std::move(grp));
        } else {
            c->groups[it->second].windows.push_back(hwnd);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));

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

} // namespace litedock
