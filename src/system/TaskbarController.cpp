#include "system/TaskbarController.h"
#include "utils/Logger.h"

#include <ole2.h>
#include <UIAutomation.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <string>

using Microsoft::WRL::ComPtr;

namespace litedock {

namespace {

std::atomic<bool> g_litedockHidTaskbar{false};
std::atomic<bool> g_trayCloakedLayered{false};
std::atomic<LONG_PTR> g_trayOrigExStyle{0};
std::atomic<HWND> g_ovCloakedHwnd{nullptr};
std::atomic<LONG_PTR> g_ovOrigExStyle{0};

struct CloakedBarEntry {
    HWND hwnd = nullptr;
    LONG_PTR origExStyle = 0;
    bool wasVisible = true;
};
std::vector<CloakedBarEntry> g_cloakedSecondaryBars;

void CloakSecondaryTaskbars() {
    if (!g_cloakedSecondaryBars.empty()) return;
    EnumWindows([](HWND hwnd, LPARAM) -> BOOL {
        wchar_t cls[64] = {};
        if (GetClassNameW(hwnd, cls, 64) > 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
            CloakedBarEntry entry;
            entry.hwnd = hwnd;
            entry.wasVisible = IsWindowVisible(hwnd) != FALSE;
            entry.origExStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
            if (!(entry.origExStyle & WS_EX_LAYERED)) {
                SetWindowLongPtrW(hwnd, GWL_EXSTYLE, entry.origExStyle | WS_EX_LAYERED);
            }
            // Secondary bars do not need Win+B focus, so alpha=0 keeps them 100% invisible while tray popup is open
            SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
            g_cloakedSecondaryBars.push_back(entry);
        }
        return TRUE;
    }, 0);
}

void UncloakSecondaryTaskbars(bool keepHidden) {
    for (const auto& entry : g_cloakedSecondaryBars) {
        if (!entry.hwnd || !IsWindow(entry.hwnd)) continue;
        if (keepHidden) {
            ShowWindow(entry.hwnd, SW_HIDE);
        }
        SetLayeredWindowAttributes(entry.hwnd, 0, 255, LWA_ALPHA);
        if (!(entry.origExStyle & WS_EX_LAYERED)) {
            SetWindowLongPtrW(entry.hwnd, GWL_EXSTYLE, entry.origExStyle);
        }
    }
    g_cloakedSecondaryBars.clear();
}

void CloakWindowAlphaZero(HWND hwnd, std::atomic<HWND>& trackedHwnd, std::atomic<LONG_PTR>& origStyleSlot) {
    if (!hwnd || !IsWindow(hwnd)) return;
    if (trackedHwnd.load() == hwnd) return;
    LONG_PTR orig = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    origStyleSlot.store(orig);
    if (!(orig & WS_EX_LAYERED)) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, orig | WS_EX_LAYERED);
    }
    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    trackedHwnd.store(hwnd);
}

void UncloakWindowAlpha(std::atomic<HWND>& trackedHwnd, std::atomic<LONG_PTR>& origStyleSlot) {
    HWND hwnd = trackedHwnd.exchange(nullptr);
    if (!hwnd || !IsWindow(hwnd)) return;
    SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA);
    LONG_PTR orig = origStyleSlot.load();
    if (!(orig & WS_EX_LAYERED)) {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, orig);
    }
}

// Programmatically invokes the Win11 taskbar tray chevron ("显示隐藏的图标" / "Show Hidden Icons")
// via UI Automation InvokePattern so the overflow island opens in pointer/programmatic focus state
// WITHOUT the white keyboard focus rectangle or auto-popping tooltip on the first tray icon!
bool TryInvokeTrayChevronViaUia(HWND mainTray) {
    if (!mainTray) return false;

    ComPtr<IUIAutomation> uia;
    if (FAILED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) || !uia) {
        return false;
    }

    ComPtr<IUIAutomationElement> root;
    if (FAILED(uia->ElementFromHandle(mainTray, &root)) || !root) {
        return false;
    }

    VARIANT vBtn;
    VariantInit(&vBtn);
    vBtn.vt = VT_I4;
    vBtn.lVal = UIA_ButtonControlTypeId;
    ComPtr<IUIAutomationCondition> btnCond;
    if (FAILED(uia->CreatePropertyCondition(UIA_ControlTypePropertyId, vBtn, &btnCond)) || !btnCond) {
        return false;
    }

    ComPtr<IUIAutomationElementArray> buttons;
    if (FAILED(root->FindAll(TreeScope_Descendants, btnCond.Get(), &buttons)) || !buttons) {
        return false;
    }

    int count = 0;
    buttons->get_Length(&count);

    // Find the chevron button: matches AutomationId "SystemTrayIcon" with leftmost X inside TrayNotifyWnd,
    // or ClassName "SystemTray.ChevronIconView", or localized Name containing "隐藏的图标"/"Hidden Icons".
    ComPtr<IUIAutomationElement> bestBtn;
    double bestLeft = 1e9;

    HWND notifyHwnd = FindWindowExW(mainTray, nullptr, L"TrayNotifyWnd", nullptr);
    RECT notifyRc = {};
    bool hasNotifyRect = (notifyHwnd && GetWindowRect(notifyHwnd, &notifyRc));

    for (int i = 0; i < count; ++i) {
        ComPtr<IUIAutomationElement> el;
        if (FAILED(buttons->GetElement(i, &el)) || !el) continue;

        BSTR bAid = nullptr, bCls = nullptr, bName = nullptr;
        el->get_CurrentAutomationId(&bAid);
        el->get_CurrentClassName(&bCls);
        el->get_CurrentName(&bName);

        std::wstring aid = bAid ? bAid : L"";
        std::wstring cls = bCls ? bCls : L"";
        std::wstring name = bName ? bName : L"";
        if (bAid) SysFreeString(bAid);
        if (bCls) SysFreeString(bCls);
        if (bName) SysFreeString(bName);

        bool exactMatch = (cls.find(L"Chevron") != std::wstring::npos) ||
                          (name.find(L"隐藏的图标") != std::wstring::npos) ||
                          (name.find(L"Hidden Icons") != std::wstring::npos) ||
                          (name.find(L"Notification Chevron") != std::wstring::npos);

        if (exactMatch) {
            bestBtn = el;
            break;
        }

        if (aid == L"SystemTrayIcon" && hasNotifyRect) {
            RECT r = {};
            if (SUCCEEDED(el->get_CurrentBoundingRectangle(&r)) &&
                r.left >= notifyRc.left - 8 && r.right <= notifyRc.right + 8 &&
                r.right > r.left && static_cast<double>(r.left) < bestLeft) {
                bestLeft = static_cast<double>(r.left);
                bestBtn = el;
            }
        }
    }

    if (!bestBtn) return false;

    ComPtr<IUIAutomationInvokePattern> invoke;
    if (SUCCEEDED(bestBtn->GetCurrentPatternAs(UIA_InvokePatternId, IID_PPV_ARGS(&invoke))) && invoke) {
        return SUCCEEDED(invoke->Invoke());
    }
    return false;
}

void CALLBACK OverflowCreateShowHook(
    HWINEVENTHOOK, DWORD, HWND hwnd, LONG idObject, LONG idChild, DWORD, DWORD) {
    if (idObject != OBJID_WINDOW || idChild != CHILDID_SELF || !hwnd) return;
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) > 0 &&
        (wcscmp(cls, L"TopLevelWindowForOverflowXamlIsland") == 0 ||
         wcscmp(cls, L"NotifyIconOverflowWindow") == 0)) {
        CloakWindowAlphaZero(hwnd, g_ovCloakedHwnd, g_ovOrigExStyle);
    }
}

BOOL CALLBACK EnumSecondaryTaskbars(HWND hwnd, LPARAM lParam) {
    wchar_t cls[64] = {};
    if (GetClassNameW(hwnd, cls, 64) > 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") == 0) {
        auto* list = reinterpret_cast<std::vector<HWND>*>(lParam);
        list->push_back(hwnd);
    }
    return TRUE;
}

bool IsTrayRelatedWindowClass(HWND hwnd) {
    if (!hwnd) return false;
    wchar_t cls[128] = {};
    if (GetClassNameW(hwnd, cls, 128) <= 0) return false;
    std::wstring name(cls);
    return name == L"Shell_TrayWnd" ||
           name == L"Shell_SecondaryTrayWnd" ||
           name == L"NotifyIconOverflowWindow" ||
           name == L"TopLevelWindowForOverflowXamlIsland" ||
           name == L"Xaml_WindowedPopupClass" ||
           name == L"Windows.UI.Core.CoreWindow" ||
           name == L"ControlCenterWindow" ||
           name == L"#32768";
}

} // namespace

TaskbarController::~TaskbarController() {
    RestoreTaskbar();
}

std::vector<HWND> TaskbarController::FindTaskbarWindows() {
    std::vector<HWND> result;
    if (HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr)) {
        result.push_back(mainTray);
    }
    EnumWindows(EnumSecondaryTaskbars, reinterpret_cast<LPARAM>(&result));
    return result;
}

HWND TaskbarController::FindOverflowPopup() {
    HWND ov = FindWindowW(L"TopLevelWindowForOverflowXamlIsland", nullptr);
    if (!ov) {
        ov = FindWindowW(L"NotifyIconOverflowWindow", nullptr);
    }
    return ov;
}

void TaskbarController::RestoreTrayAlphaIfCloaked(HWND tray) {
    if (!tray || !g_trayCloakedLayered.load()) return;
    SetLayeredWindowAttributes(tray, 0, 255, LWA_ALPHA);
    LONG_PTR orig = g_trayOrigExStyle.load();
    if (!(orig & WS_EX_LAYERED)) {
        SetWindowLongPtrW(tray, GWL_EXSTYLE, orig);
    }
    g_trayCloakedLayered.store(false);
}

void TaskbarController::DismissExplorerTrayTooltips() {
    HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!mainTray) return;
    DWORD explorerPid = 0;
    GetWindowThreadProcessId(mainTray, &explorerPid);
    if (explorerPid == 0) return;

    struct Ctx {
        DWORD explorerPid;
    } ctx{explorerPid};

    EnumWindows([](HWND h, LPARAM lParam) -> BOOL {
        auto* c = reinterpret_cast<Ctx*>(lParam);
        if (!IsWindowVisible(h)) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(h, &pid);
        if (pid != c->explorerPid) return TRUE;

        wchar_t cls[64] = {};
        if (GetClassNameW(h, cls, 64) <= 0) return TRUE;
        if (wcscmp(cls, L"Xaml_WindowedPopupClass") != 0 &&
            wcscmp(cls, L"tooltips_class32") != 0) {
            return TRUE;
        }

        RECT rc = {};
        if (!GetWindowRect(h, &rc)) return TRUE;
        int w = rc.right - rc.left;
        int hPx = rc.bottom - rc.top;

        // Small tooltip bubbles near the bottom / tray popup area (e.g. "显示隐藏的图标" or first-item focus tooltip)
        HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(mon, &mi)) {
            if (w > 20 && w <= 360 && hPx > 12 && hPx <= 84 && rc.bottom >= mi.rcMonitor.bottom - 460) {
                ShowWindow(h, SW_HIDE);
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
}

void TaskbarController::ApplyVisibility(bool show) {
    auto bars = FindTaskbarWindows();
    for (HWND bar : bars) {
        if (show) {
            RestoreTrayAlphaIfCloaked(bar);
            ShowWindow(bar, SW_SHOWNOACTIVATE);
            SetWindowPos(bar, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
        } else {
            ShowWindow(bar, SW_HIDE);
        }
    }
}

void TaskbarController::SendWinB() {
    INPUT inputs[4] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = 'B';
    inputs[2].type = INPUT_KEYBOARD;
    inputs[2].ki.wVk = 'B';
    inputs[2].ki.dwFlags = KEYEVENTF_KEYUP;
    inputs[3].type = INPUT_KEYBOARD;
    inputs[3].ki.wVk = VK_LWIN;
    inputs[3].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(4, inputs, sizeof(INPUT));
}

void TaskbarController::SendVk(WORD vk) {
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = vk;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = vk;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void TaskbarController::SetHideTaskbarEnabled(bool enabled) {
    hideEnabled_ = enabled;
    peeking_ = false;
    trayPopupOpen_ = false;
    if (hideEnabled_) {
        ApplyVisibility(false);
        g_litedockHidTaskbar.store(true);
    } else {
        ApplyVisibility(true);
        g_litedockHidTaskbar.store(false);
    }
}

void TaskbarController::ToggleTrayPopup(POINT anchorScreenPt, int fallbackAutoRehideMs) {
    // Reentrancy guard: prevent recursive calls if user double-clicks tray button while pumping messages
    static std::atomic<bool> s_inToggle{false};
    bool expected = false;
    if (!s_inToggle.compare_exchange_strong(expected, true)) {
        return;
    }
    struct ReentryReset {
        std::atomic<bool>& flag;
        ~ReentryReset() { flag.store(false); }
    } resetGuard{s_inToggle};

    // 1. If overflow popup is currently open, dismiss it through XAML's own ESC handler
    //    (never call ShowWindow(SW_HIDE) directly, which desyncs Win11's XAML toggle state).
    HWND existingOv = FindOverflowPopup();
    if (existingOv && IsWindowVisible(existingOv)) {
        if (GetForegroundWindow() != existingOv) {
            SetForegroundWindow(existingOv);
            Sleep(20);
        }
        SendVk(VK_ESCAPE);
        Sleep(45);
        HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
        if (mainTray && GetForegroundWindow() == mainTray) {
            HWND targetFocus = (prevForegroundBeforeTray_ && IsWindow(prevForegroundBeforeTray_) &&
                                IsWindowVisible(prevForegroundBeforeTray_))
                                   ? prevForegroundBeforeTray_
                                   : FindWindowW(L"Progman", nullptr);
            if (targetFocus) {
                SetForegroundWindow(targetFocus);
            }
        }
        trayPopupOpen_ = false;
        tooltipCleanupTicks_ = 4; // Defer secondary bar uncloak & tooltip sweep ~600ms until Explorer finishes collapsing
        if (hideEnabled_) {
            ApplyVisibility(false);
        }
        DismissExplorerTrayTooltips();
        return;
    }

    HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!mainTray) return;

    HWND curFg = GetForegroundWindow();
    if (curFg && curFg != mainTray && !IsTrayRelatedWindowClass(curFg)) {
        prevForegroundBeforeTray_ = curFg;
    } else {
        prevForegroundBeforeTray_ = nullptr;
    }

    bool trayWasVisible = IsWindowVisible(mainTray) != FALSE;
    // Detect if system taskbar is auto-hidden (collapsed to bottom edge)
    RECT trayRc = {};
    bool trayCollapsed = false;
    HMONITOR mon = MonitorFromPoint(anchorScreenPt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi = {};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi) && GetWindowRect(mainTray, &trayRc)) {
        trayCollapsed = (trayRc.top >= mi.rcMonitor.bottom - 6);
    }

    bool shouldKeepTaskbarHidden = hideEnabled_ || !trayWasVisible || trayCollapsed;

    // 2. Cloak both Shell_TrayWnd AND the overflow popup at alpha=0 BEFORE invoking Win+B -> Enter,
    //    so neither the taskbar nor the overflow popup ever flashes at the old bottom-right position!
    if (existingOv) {
        CloakWindowAlphaZero(existingOv, g_ovCloakedHwnd, g_ovOrigExStyle);
    }

    // Temporary WinEventHook intercepts even a brand-new overflow window before its first painted frame
    DWORD explorerPid = 0;
    GetWindowThreadProcessId(mainTray, &explorerPid);
    HWINEVENTHOOK ovHook = nullptr;
    if (explorerPid != 0) {
        ovHook = SetWinEventHook(
            EVENT_OBJECT_CREATE, EVENT_OBJECT_SHOW, nullptr, OverflowCreateShowHook,
            explorerPid, 0, WINEVENT_OUTOFCONTEXT);
    }

    if (shouldKeepTaskbarHidden) {
        // Keep secondary monitor taskbars 100% invisible so Win+B / overflow doesn't pop them up on other displays
        CloakSecondaryTaskbars();

        LONG_PTR origEx = GetWindowLongPtrW(mainTray, GWL_EXSTYLE);
        g_trayOrigExStyle.store(origEx);
        if (!(origEx & WS_EX_LAYERED)) {
            SetWindowLongPtrW(mainTray, GWL_EXSTYLE, origEx | WS_EX_LAYERED);
        }
        // Use alpha=1 (0.4% opacity, visually invisible) instead of 0 so Win11 still allows Win+B focus!
        SetLayeredWindowAttributes(mainTray, 0, 1, LWA_ALPHA);
        g_trayCloakedLayered.store(true);

        if (!trayWasVisible) {
            ShowWindow(mainTray, SW_SHOW);
            Sleep(75); // Let Win11 XAML taskbar finish waking up before Win+B
        }
    }

    // 3. Trigger native Win11 overflow popup:
    //    Prefer UI Automation InvokePattern on the tray chevron button (no white keyboard focus box!).
    //    If XAML island was dormant (auto-hidden taskbar), wake it via Win+B first, then invoke via UIA.
    bool invokedViaUia = TryInvokeTrayChevronViaUia(mainTray);
    if (!invokedViaUia) {
        SendWinB();
        Sleep(120);
        invokedViaUia = TryInvokeTrayChevronViaUia(mainTray);
        if (!invokedViaUia) {
            SendVk(VK_RETURN);
        }
    }

    HWND ov = nullptr;
    for (int i = 0; i < 80; ++i) {
        // Fallback if UIA invoke didn't open within 180ms or XAML toggle state needed sync
        if (i == 36) {
            if (invokedViaUia) {
                SendWinB();
                Sleep(100);
            }
            SendVk(VK_RETURN);
        }
        // Pump pending hook callbacks quickly without blocking
        MSG msg = {};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        ov = FindOverflowPopup();
        if (ov && IsWindowVisible(ov)) {
            CloakWindowAlphaZero(ov, g_ovCloakedHwnd, g_ovOrigExStyle);
            break;
        }
        Sleep(5);
    }

    if (ovHook) {
        UnhookWinEvent(ovHook);
    }

    // 4. Immediately re-hide Shell_TrayWnd and restore its alpha/exStyle so the taskbar stays completely hidden
    if (shouldKeepTaskbarHidden) {
        ShowWindow(mainTray, SW_HIDE);
        RestoreTrayAlphaIfCloaked(mainTray);
    }

    // 5. Move the still-invisible overflow popup directly above the Dock's tray button,
    //    wait one DWM composition frame, then reveal it cleanly in-place (zero flash at old corner!).
    if (ov && IsWindowVisible(ov)) {
        RECT ovRc = {};
        if (GetWindowRect(ov, &ovRc)) {
            int ovW = ovRc.right - ovRc.left;
            int ovH = ovRc.bottom - ovRc.top;
            int x = anchorScreenPt.x - ovW / 2;
            int y = anchorScreenPt.y - ovH - 10;

            if (GetMonitorInfoW(mon, &mi)) {
                int margin = 12;
                x = std::clamp(x, static_cast<int>(mi.rcMonitor.left + margin),
                               std::max(static_cast<int>(mi.rcMonitor.left + margin),
                                        static_cast<int>(mi.rcMonitor.right - ovW - margin)));
                y = std::clamp(y, static_cast<int>(mi.rcMonitor.top + margin),
                               std::max(static_cast<int>(mi.rcMonitor.top + margin),
                                        static_cast<int>(mi.rcMonitor.bottom - ovH - margin)));
            }

            SetWindowPos(ov, HWND_TOPMOST, x, y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
            // Hide keyboard focus indicator rectangle and clear any auto-popped first-item tooltip
            SendMessageTimeoutW(ov, WM_UPDATEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0, SMTO_ABORTIFHUNG, 30, nullptr);
            if (HWND inputSite = FindWindowExW(ov, nullptr, L"Windows.UI.Input.InputSite.WindowClass", nullptr)) {
                PostMessageW(inputSite, WM_MOUSEMOVE, 0, MAKELPARAM(2, 2));
            } else {
                PostMessageW(ov, WM_MOUSEMOVE, 0, MAKELPARAM(2, 2));
            }
            Sleep(18); // Allow DWM to commit the relocated position before uncloaking
        }

        UncloakWindowAlpha(g_ovCloakedHwnd, g_ovOrigExStyle);
        SetWindowPos(ov, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
        DismissExplorerTrayTooltips();

        trayPopupOpen_ = true;
        peeking_ = false;
        tooltipCleanupTicks_ = 0;
        restoreHiddenAfterPeek_ = (hideEnabled_ || !trayWasVisible);
        peekStartTick_ = GetTickCount64();
        Logger::Info(L"Opened Win11 native tray overflow popup directly above Dock button (zero-flash).");
        return;
    }

    UncloakWindowAlpha(g_ovCloakedHwnd, g_ovOrigExStyle);
    UncloakSecondaryTaskbars(hideEnabled_);

    // Fallback: if system has no overflow popup (all tray icons pinned outside overflow), peek taskbar briefly
    if (trayCollapsed && !hideEnabled_) {
        ShowWindow(mainTray, SW_SHOWNOACTIVATE);
    }
    TriggerTrayPeek(fallbackAutoRehideMs);
}

void TaskbarController::TriggerTrayPeek(int autoRehideMs) {
    autoRehideMs_ = (autoRehideMs < 300) ? 300 : autoRehideMs;

    if (peeking_) {
        peeking_ = false;
        if (restoreHiddenAfterPeek_ || hideEnabled_) {
            ApplyVisibility(false);
        }
        return;
    }

    HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    bool currentlyVisible = mainTray && IsWindowVisible(mainTray);

    if (currentlyVisible && !hideEnabled_) {
        SendWinB();
        return;
    }

    restoreHiddenAfterPeek_ = !currentlyVisible || hideEnabled_;
    peeking_ = true;
    trayPopupOpen_ = false;
    peekStartTick_ = GetTickCount64();
    leftTaskbarTick_ = 0;

    ApplyVisibility(true);
    Logger::Info(L"Full taskbar peek triggered.");
}

bool TaskbarController::IsPointNearTaskbar(POINT pt) {
    auto bars = FindTaskbarWindows();
    for (HWND bar : bars) {
        RECT rc = {};
        if (GetWindowRect(bar, &rc)) {
            RECT padded = rc;
            padded.top -= 48;
            if (PtInRect(&padded, pt)) {
                return true;
            }
        }
    }
    return false;
}

bool TaskbarController::IsTrayPopupActive() {
    HWND fg = GetForegroundWindow();
    if (IsTrayRelatedWindowClass(fg)) return true;

    POINT pt = {};
    if (GetCursorPos(&pt)) {
        HWND under = WindowFromPoint(pt);
        HWND root = under ? GetAncestor(under, GA_ROOT) : nullptr;
        if (IsTrayRelatedWindowClass(under) || IsTrayRelatedWindowClass(root)) {
            return true;
        }
    }

    HWND ov = FindOverflowPopup();
    if (ov && IsWindowVisible(ov)) return true;
    return false;
}

bool TaskbarController::UpdatePeekState() {
    // Mode 1: Direct overflow popup active
    if (trayPopupOpen_) {
        HWND ov = FindOverflowPopup();
        bool stillOpen = (ov && IsWindowVisible(ov));
        if (!stillOpen) {
            // Also wait if user just right-clicked a tray icon and opened a classic context menu (#32768)
            HWND fg = GetForegroundWindow();
            if (fg) {
                wchar_t cls[64] = {};
                if (GetClassNameW(fg, cls, 64) > 0 && wcscmp(cls, L"#32768") == 0) {
                    return true;
                }
            }
            trayPopupOpen_ = false;
            HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
            // If closing the overflow popup returned keyboard focus to Shell_TrayWnd (which spawns the
            // "显示隐藏的图标" focus tooltip), move focus away immediately and hide any stray tooltip.
            if (mainTray && GetForegroundWindow() == mainTray) {
                HWND fallback = (prevForegroundBeforeTray_ && IsWindow(prevForegroundBeforeTray_) &&
                                 IsWindowVisible(prevForegroundBeforeTray_))
                                    ? prevForegroundBeforeTray_
                                    : FindWindowW(L"Progman", nullptr);
                if (fallback) SetForegroundWindow(fallback);
            }
            if (hideEnabled_) {
                ApplyVisibility(false);
            } else if (mainTray && !IsWindowVisible(mainTray)) {
                ShowWindow(mainTray, SW_SHOWNOACTIVATE);
            }
            DismissExplorerTrayTooltips();
            tooltipCleanupTicks_ = 4; // Keep sweeping stray tooltip & defer secondary uncloak ~600ms, then stop timer (0% CPU)
            return true;
        }
        return true;
    }

    if (tooltipCleanupTicks_ > 0) {
        --tooltipCleanupTicks_;
        DismissExplorerTrayTooltips();
        if (tooltipCleanupTicks_ == 0) {
            UncloakSecondaryTaskbars(hideEnabled_);
            return false;
        }
        return true;
    }

    // Mode 2: Full taskbar peek active
    if (!peeking_) return false;

    ULONGLONG now = GetTickCount64();
    if (now - peekStartTick_ < 1800) {
        leftTaskbarTick_ = 0;
        return true;
    }

    POINT pt = {};
    GetCursorPos(&pt);
    if (IsPointNearTaskbar(pt) || IsTrayPopupActive()) {
        leftTaskbarTick_ = 0;
        return true;
    }

    if (leftTaskbarTick_ == 0) {
        leftTaskbarTick_ = now;
        return true;
    }

    if (static_cast<int>(now - leftTaskbarTick_) >= autoRehideMs_) {
        peeking_ = false;
        if (restoreHiddenAfterPeek_ || hideEnabled_) {
            ApplyVisibility(false);
        }
        return false;
    }
    return true;
}

void TaskbarController::EnforceHiddenIfEnabled() {
    if (!hideEnabled_ || peeking_ || trayPopupOpen_) return;
    auto bars = FindTaskbarWindows();
    for (HWND bar : bars) {
        if (bar && IsWindowVisible(bar)) {
            ShowWindow(bar, SW_HIDE);
        }
    }
}

void TaskbarController::RestoreTaskbar() {
    peeking_ = false;
    trayPopupOpen_ = false;
    UncloakWindowAlpha(g_ovCloakedHwnd, g_ovOrigExStyle);
    UncloakSecondaryTaskbars(false);
    HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    RestoreTrayAlphaIfCloaked(mainTray);
    if (hideEnabled_ || g_litedockHidTaskbar.load()) {
        ApplyVisibility(true);
        g_litedockHidTaskbar.store(false);
        hideEnabled_ = false;
    } else if (mainTray && !IsWindowVisible(mainTray)) {
        ShowWindow(mainTray, SW_SHOWNOACTIVATE);
    }
}

void TaskbarController::EmergencyRestoreIfNeeded() {
    UncloakWindowAlpha(g_ovCloakedHwnd, g_ovOrigExStyle);
    UncloakSecondaryTaskbars(false);
    HWND mainTray = FindWindowW(L"Shell_TrayWnd", nullptr);
    RestoreTrayAlphaIfCloaked(mainTray);
    if (g_litedockHidTaskbar.load()) {
        ApplyVisibility(true);
        g_litedockHidTaskbar.store(false);
    }
}

} // namespace litedock
