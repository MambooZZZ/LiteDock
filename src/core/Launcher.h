#pragma once

#include "core/DockItem.h"

namespace litedock {

class Launcher {
public:
    static void OpenStartMenu();

    // Launches the app, or switches/minimizes existing window if singleInstance is true.
    // Returns true if a new process was launched (good trigger for bounce animation).
    static bool ActivateOrLaunch(const DockItem& item, bool singleInstance);

    static void FocusOrToggleWindow(HWND hwnd);
    static void LaunchNewInstance(const DockItem& item, bool runAsAdmin = false);
};

} // namespace litedock
