#pragma once

#include <windows.h>
#include <functional>

namespace litedock {

// Zero-polling 2px transparent strip at the bottom edge of the primary monitor.
// Detects intentional edge swipe (or hover dwell) to summon the Dock when auto-hidden.
class EdgeHideManager {
public:
    using ActivateCallback = std::function<void()>;

    EdgeHideManager() = default;
    ~EdgeHideManager();

    bool Initialize(HINSTANCE hInst, const RECT& monitorRect, bool swipeMode, ActivateCallback onActivate);
    void UpdateMonitorRect(const RECT& monitorRect);
    void SetSwipeMode(bool swipeMode) { swipeMode_ = swipeMode; }
    void SetTriggerActive(bool active);
    void Destroy();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);

    HWND triggerHwnd_ = nullptr;
    bool swipeMode_ = true;
    bool active_ = false;
    bool tracking_ = false;
    POINT entryPt_ = {};
    ActivateCallback onActivate_;

    static constexpr UINT_PTR kDwellTimerId = 3001;
};

} // namespace litedock
