#pragma once

#include <windows.h>
#include <vector>

namespace litedock {

class TaskbarController {
public:
    TaskbarController() = default;
    ~TaskbarController();

    // Controls whether LiteDock itself keeps the Windows taskbar hidden.
    void SetHideTaskbarEnabled(bool enabled);
    bool IsHideTaskbarEnabled() const { return hideEnabled_; }

    // Directly opens/closes the Win11 native tray overflow popup (TopLevelWindowForOverflowXamlIsland)
    // positioned above anchorScreenPt while keeping the system taskbar hidden.
    // Falls back to TriggerTrayPeek if the system has no overflow popup available.
    void ToggleTrayPopup(POINT anchorScreenPt, int fallbackAutoRehideMs);

    // Temporarily reveals the full Win11 taskbar & system tray, auto-rehiding after leaving.
    void TriggerTrayPeek(int autoRehideMs);

    // Called periodically (~150ms) ONLY while IsActive() is true.
    // Returns true if tray popup or taskbar peek is still active; false once closed (caller kills timer).
    bool UpdatePeekState();

    bool IsPeeking() const { return peeking_ || trayPopupOpen_; }
    bool IsTrayPopupOpen() const { return trayPopupOpen_; }

    // Restores system taskbar if LiteDock hid it.
    void RestoreTaskbar();

    // Event-driven guard: if hideSystemTaskbar is enabled and not peeking, re-hide any taskbar
    // window that Windows Explorer tried to resurface due to app notifications or flashing alerts.
    void EnforceHiddenIfEnabled();

    // Crash / exit safety net.
    static void EmergencyRestoreIfNeeded();

private:
    static std::vector<HWND> FindTaskbarWindows();
    static HWND FindOverflowPopup();
    static void ApplyVisibility(bool show);
    static void RestoreTrayAlphaIfCloaked(HWND tray);
    static void DismissExplorerTrayTooltips();
    static bool IsPointNearTaskbar(POINT pt);
    static bool IsTrayPopupActive();
    static void SendWinB();
    static void SendVk(WORD vk);

    bool hideEnabled_ = false;
    bool peeking_ = false;
    bool trayPopupOpen_ = false;
    bool restoreHiddenAfterPeek_ = false;
    int autoRehideMs_ = 900;
    int tooltipCleanupTicks_ = 0;
    HWND prevForegroundBeforeTray_ = nullptr;
    ULONGLONG peekStartTick_ = 0;
    ULONGLONG leftTaskbarTick_ = 0;
};

} // namespace litedock
