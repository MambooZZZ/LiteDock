#pragma once

#include "core/DockItem.h"

#include <windows.h>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace litedock {

struct RunningAppGroup {
    std::wstring groupKey;         // Stable identity key (normalized exe path, aumid, or sub-window key)
    std::wstring exePathLower;
    std::wstring originalExePath;
    std::wstring aumid;            // Non-empty for UWP / Packaged Win11 apps (Settings, Terminal, etc.)
    std::wstring label;
    bool isAuxiliaryWindow = false;// True for distinct sub-windows (e.g. WeChat image preview) that shouldn't merge into pinned icon
    std::vector<HWND> windows;
};

class WindowTracker {
public:
    using ChangeCallback = std::function<void()>;

    WindowTracker() = default;
    ~WindowTracker();

    bool Start(HWND dockHwnd, ChangeCallback onChange);
    void Stop();

    // Enumerates currently open top-level user application windows, grouped by exe path.
    std::vector<RunningAppGroup> QueryRunningGroups() const;

    // Checks if any non-dock app window on the primary monitor is maximized/fullscreen.
    bool HasMaximizedWindowOnMonitor(HMONITOR monitor) const;

    static bool IsUserAppWindow(HWND hwnd, HWND ignoreDockHwnd);

private:
    static void CALLBACK WinEventProc(
        HWINEVENTHOOK hHook, DWORD event, HWND hwnd, LONG idObject,
        LONG idChild, DWORD dwEventThread, DWORD dwmsEventTime);

    HWND dockHwnd_ = nullptr;
    ChangeCallback onChange_;
    std::vector<HWINEVENTHOOK> hooks_;
    static WindowTracker* s_instance_;
};

} // namespace litedock
