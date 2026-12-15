#include "ui/DockWindow.h"
#include "utils/Logger.h"

#include <shellapi.h>

namespace litedock {

namespace {
constexpr wchar_t kDockClassName[] = L"LiteDockWindowClass";

// Windows Foreground Lock can silently ignore Z-order band transitions (e.g. HWND_TOPMOST / HWND_NOTOPMOST)
// requested by a background process. Temporarily attaching thread input ensures deterministic Z-order updates
// without stealing focus or activating the tool window.
void ForceZOrderNoActivate(HWND hwnd, HWND insertAfter, int x, int y, int width, int height, UINT extraFlags) {
    if (!hwnd) return;
    HWND fg = GetForegroundWindow();
    DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD curTid = GetCurrentThreadId();
    bool attached = false;
    if (fgTid != 0 && fgTid != curTid) {
        attached = AttachThreadInput(curTid, fgTid, TRUE) != FALSE;
    }
    SetWindowPos(hwnd, insertAfter, x, y, width, height, SWP_NOACTIVATE | extraFlags);
    if (attached) {
        AttachThreadInput(curTid, fgTid, FALSE);
    }
}
}

DockWindow::~DockWindow() {
    Destroy();
}

bool DockWindow::Create(HINSTANCE hInst, int x, int y, int width, int height, MessageHandler handler) {
    handler_ = std::move(handler);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kDockClassName;
    RegisterClassExW(&wc);

    DWORD exStyle = WS_EX_LAYERED | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_ACCEPTFILES;
    hwnd_ = CreateWindowExW(
        exStyle,
        kDockClassName,
        L"LiteDock",
        WS_POPUP,
        x, y, width, height,
        nullptr, nullptr, hInst, this);

    if (!hwnd_) {
        Logger::Error(L"Failed to create DockWindow.");
        return false;
    }

    // Allow drag & drop even if launched from different privilege level
    ChangeWindowMessageFilterEx(hwnd_, WM_DROPFILES, MSGFLT_ALLOW, nullptr);
    ChangeWindowMessageFilterEx(hwnd_, 0x0049 /*WM_COPYGLOBALDATA*/, MSGFLT_ALLOW, nullptr);

    // Register Shell Hook to receive HSHELL_FLASH (taskbar message alerts like WeChat/QQ)
    // and TaskbarCreated to recover seamlessly if Windows Explorer restarts
    shellHookMsg_ = RegisterWindowMessageW(L"SHELLHOOK");
    taskbarCreatedMsg_ = RegisterWindowMessageW(L"TaskbarCreated");
    if (shellHookMsg_ != 0) {
        shellHookRegistered_ = RegisterShellHookWindow(hwnd_) != FALSE;
    }

    // Start hidden until the first Direct2D frame is rendered and UpdateAutoHideState() decides visibility
    visible_ = false;
    return true;
}

void DockWindow::ReRegisterShellHook() {
    if (!hwnd_ || shellHookMsg_ == 0) return;
    if (shellHookRegistered_) {
        DeregisterShellHookWindow(hwnd_);
    }
    shellHookRegistered_ = RegisterShellHookWindow(hwnd_) != FALSE;
}

HWND DockWindow::FindDesktopShellHost() {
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

void DockWindow::DetachDesktopOwner() {
    if (!hwnd_) {
        desktopOwner_ = nullptr;
        return;
    }
    if (GetWindow(hwnd_, GW_OWNER) != nullptr) {
        SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, 0);
    }
    desktopOwner_ = nullptr;
}

bool DockWindow::SetDesktopAnchored(bool keepBelowApps) {
    if (!hwnd_) return false;
    HWND host = FindDesktopShellHost();
    if (!host || !IsWindow(host)) {
        DetachDesktopOwner();
        return false;
    }

    bool alreadyVis = IsWindowVisible(hwnd_) != FALSE;
    bool alreadyTop = (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    HWND curOwner = GetWindow(hwnd_, GW_OWNER);

    if (alreadyTop) {
        ForceZOrderNoActivate(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);
    }

    bool ownerChanged = (curOwner != host);
    if (ownerChanged) {
        SetWindowLongPtrW(hwnd_, GWLP_HWNDPARENT, reinterpret_cast<LONG_PTR>(host));
    }
    desktopOwner_ = host;
    visible_ = true;

    // For a Progman/WorkerW-owned window, Win32 clamps HWND_BOTTOM to strictly immediately above its owner
    // (hostZ - 1): strictly below every normal user app window, yet raised/lowered ATOMICALLY in the exact
    // same kernel/DWM frame whenever Win+D raises or lowers the desktop shell host!
    bool directlyAboveHost = (GetWindow(hwnd_, GW_HWNDNEXT) == host);
    if (!alreadyVis || ownerChanged || alreadyTop) {
        UINT flags = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (alreadyVis ? 0u : SWP_SHOWWINDOW);
        SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, flags);
    } else if (keepBelowApps && !directlyAboveHost) {
        SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else if (!keepBelowApps && !directlyAboveHost) {
        // Verify we are not somehow below host; if above host already, do nothing (zero DWM redraw!)
        bool aboveHost = false;
        for (HWND h = GetTopWindow(nullptr); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
            if (h == hwnd_) { aboveHost = true; break; }
            if (h == host) { aboveHost = false; break; }
        }
        if (!aboveHost) {
            SetWindowPos(hwnd_, HWND_BOTTOM, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    }
    return true;
}

void DockWindow::Destroy() {
    if (hwnd_) {
        DetachDesktopOwner();
        if (shellHookRegistered_) {
            DeregisterShellHookWindow(hwnd_);
            shellHookRegistered_ = false;
        }
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

void DockWindow::MoveAndResize(int x, int y, int width, int height, bool topMost) {
    if (!hwnd_) return;
    UINT flags = (visible_ ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
    if (topMost) {
        DetachDesktopOwner();
        ForceZOrderNoActivate(hwnd_, HWND_TOPMOST, x, y, width, height, flags);
        return;
    }
    // Avoid passing HWND_NOTOPMOST when already non-topmost, since Win32 would raise the window above all normal apps
    LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    if (ex & WS_EX_TOPMOST) {
        ForceZOrderNoActivate(hwnd_, HWND_NOTOPMOST, x, y, width, height, flags);
    } else {
        SetWindowPos(hwnd_, nullptr, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE | flags);
    }
}

void DockWindow::SetVisible(bool visible, bool topMost) {
    if (!hwnd_) return;
    visible_ = visible;
    if (visible) {
        if (topMost) {
            DetachDesktopOwner();
            // Skip redundant show/z-order calls if already visible, topmost, and above Progman (prevents DWM blink)
            bool alreadyVis = IsWindowVisible(hwnd_) != FALSE;
            bool alreadyTop = (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
            bool aboveProgman = false;
            if (alreadyVis && alreadyTop) {
                HWND host = FindDesktopShellHost();
                if (!host) {
                    aboveProgman = true;
                } else {
                    for (HWND h = GetTopWindow(nullptr); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
                        if (h == hwnd_) {
                            aboveProgman = true;
                            break;
                        }
                        if (h == host) {
                            aboveProgman = false;
                            break;
                        }
                    }
                }
            }
            if (alreadyVis && alreadyTop && aboveProgman) {
                return;
            }
            // Single atomic promote + reveal (no intermediate non-topmost ShowWindow flash!)
            UINT flags = SWP_NOMOVE | SWP_NOSIZE | (alreadyVis ? 0u : SWP_SHOWWINDOW);
            ForceZOrderNoActivate(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, flags);
        } else {
            LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
            if (ex & WS_EX_TOPMOST) {
                ForceZOrderNoActivate(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0,
                                      SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
            } else if (!IsWindowVisible(hwnd_)) {
                ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
            }
        }
    } else {
        DetachDesktopOwner();
        LONG_PTR ex = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if (ex & WS_EX_TOPMOST) {
            ForceZOrderNoActivate(hwnd_, HWND_NOTOPMOST, 0, 0, 0, 0,
                                  SWP_NOMOVE | SWP_NOSIZE | SWP_HIDEWINDOW);
        } else if (IsWindowVisible(hwnd_)) {
            ShowWindow(hwnd_, SW_HIDE);
        }
    }
}

LRESULT CALLBACK DockWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = reinterpret_cast<DockWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }

    auto* self = reinterpret_cast<DockWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self && self->handler_) {
        bool handled = false;
        LRESULT res = self->handler_(hwnd, msg, wParam, lParam, handled);
        if (handled) return res;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

} // namespace litedock
