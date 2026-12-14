#include "ui/DockWindow.h"
#include "utils/Logger.h"

#include <shellapi.h>

namespace litedock {

namespace {
constexpr wchar_t kDockClassName[] = L"LiteDockWindowClass";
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
    shellHookMsg_ = RegisterWindowMessageW(L"SHELLHOOK");
    if (shellHookMsg_ != 0) {
        shellHookRegistered_ = RegisterShellHookWindow(hwnd_) != FALSE;
    }

    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    visible_ = true;
    return true;
}

void DockWindow::Destroy() {
    if (hwnd_) {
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
    HWND insertAfter = topMost ? HWND_TOPMOST : HWND_NOTOPMOST;
    UINT flags = SWP_NOACTIVATE | (visible_ ? SWP_SHOWWINDOW : SWP_HIDEWINDOW);
    SetWindowPos(hwnd_, insertAfter, x, y, width, height, flags);
}

void DockWindow::SetVisible(bool visible, bool topMost) {
    if (!hwnd_) return;
    visible_ = visible;
    if (visible) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(hwnd_, topMost ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        ShowWindow(hwnd_, SW_HIDE);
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
