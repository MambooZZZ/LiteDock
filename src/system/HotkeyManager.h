#pragma once

#include <windows.h>

namespace litedock {

class HotkeyManager {
public:
    static constexpr int kHotkeyTrayPeek = 1001;

    ~HotkeyManager();

    bool RegisterDefaults(HWND targetHwnd);
    void UnregisterAll();

private:
    HWND hwnd_ = nullptr;
    bool registeredTray_ = false;
};

} // namespace litedock
