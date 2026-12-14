#include "core/EdgeHideManager.h"

#include <cmath>
#include <cstdlib>

namespace litedock {

namespace {
constexpr wchar_t kEdgeClassName[] = L"LiteDockEdgeTriggerClass";
}

EdgeHideManager::~EdgeHideManager() {
    Destroy();
}

bool EdgeHideManager::Initialize(
    HINSTANCE hInst, const RECT& monitorRect, bool swipeMode, ActivateCallback onActivate) {
    swipeMode_ = swipeMode;
    onActivate_ = std::move(onActivate);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.lpszClassName = kEdgeClassName;
    RegisterClassExW(&wc);

    int width = monitorRect.right - monitorRect.left;
    // Keep trigger centered in the bottom 60% of the monitor so corners (e.g. tray/scrollbars) don't false-trigger
    int triggerW = (width * 6) / 10;
    int triggerX = monitorRect.left + (width - triggerW) / 2;
    int triggerH = 3;
    int triggerY = monitorRect.bottom - triggerH;

    triggerHwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_NOACTIVATE,
        kEdgeClassName,
        L"",
        WS_POPUP,
        triggerX, triggerY, triggerW, triggerH,
        nullptr, nullptr, hInst, this);

    if (!triggerHwnd_) return false;

    // Alpha = 1 makes it visually invisible while still receiving WM_MOUSEMOVE
    SetLayeredWindowAttributes(triggerHwnd_, 0, 1, LWA_ALPHA);
    return true;
}

void EdgeHideManager::UpdateMonitorRect(const RECT& monitorRect) {
    if (!triggerHwnd_) return;
    int width = monitorRect.right - monitorRect.left;
    int triggerW = (width * 6) / 10;
    int triggerX = monitorRect.left + (width - triggerW) / 2;
    int triggerH = 3;
    int triggerY = monitorRect.bottom - triggerH;

    SetWindowPos(triggerHwnd_, HWND_TOPMOST, triggerX, triggerY, triggerW, triggerH,
                 SWP_NOACTIVATE | (active_ ? SWP_SHOWWINDOW : SWP_HIDEWINDOW));
}

void EdgeHideManager::SetTriggerActive(bool active) {
    if (!triggerHwnd_) {
        active_ = active;
        return;
    }
    if (active_ == active && (active == (IsWindowVisible(triggerHwnd_) != FALSE))) {
        return;
    }
    active_ = active;
    if (active_) {
        ShowWindow(triggerHwnd_, SW_SHOWNOACTIVATE);
        SetWindowPos(triggerHwnd_, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    } else {
        KillTimer(triggerHwnd_, kDwellTimerId);
        tracking_ = false;
        ShowWindow(triggerHwnd_, SW_HIDE);
    }
}

void EdgeHideManager::Destroy() {
    if (triggerHwnd_) {
        DestroyWindow(triggerHwnd_);
        triggerHwnd_ = nullptr;
    }
}

LRESULT CALLBACK EdgeHideManager::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = reinterpret_cast<EdgeHideManager*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<EdgeHideManager*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT EdgeHideManager::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEMOVE: {
            POINT pt = {};
            GetCursorPos(&pt);
            if (!tracking_) {
                tracking_ = true;
                entryPt_ = pt;
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = triggerHwnd_;
                TrackMouseEvent(&tme);

                // Fallback dwell timer (220ms) even in swipe mode so deliberate hover also works smoothly
                SetTimer(triggerHwnd_, kDwellTimerId, swipeMode_ ? 260 : 90, nullptr);
            } else if (swipeMode_) {
                int dx = std::abs(pt.x - entryPt_.x);
                if (dx >= 18) {
                    KillTimer(triggerHwnd_, kDwellTimerId);
                    tracking_ = false;
                    if (onActivate_) onActivate_();
                }
            }
            return 0;
        }
        case WM_TIMER: {
            if (wParam == kDwellTimerId) {
                KillTimer(triggerHwnd_, kDwellTimerId);
                tracking_ = false;
                if (onActivate_) onActivate_();
            }
            return 0;
        }
        case WM_MOUSELEAVE: {
            KillTimer(triggerHwnd_, kDwellTimerId);
            tracking_ = false;
            return 0;
        }
        default:
            return DefWindowProcW(triggerHwnd_, msg, wParam, lParam);
    }
}

} // namespace litedock
