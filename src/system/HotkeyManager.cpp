#include "system/HotkeyManager.h"
#include "utils/Logger.h"

namespace litedock {

HotkeyManager::~HotkeyManager() {
    UnregisterAll();
}

bool HotkeyManager::RegisterDefaults(HWND targetHwnd) {
    UnregisterAll();
    hwnd_ = targetHwnd;
    if (!hwnd_) return false;

    // Alt + T: directly toggle Win11 system tray content popup
    registeredTray_ = RegisterHotKey(hwnd_, kHotkeyTrayPeek, MOD_ALT | MOD_NOREPEAT, 'T') != FALSE;
    if (!registeredTray_) {
        Logger::Error(L"Failed to register Alt+T hotkey (may be in use by another app).");
    }

    return registeredTray_;
}

void HotkeyManager::UnregisterAll() {
    if (hwnd_) {
        if (registeredTray_) UnregisterHotKey(hwnd_, kHotkeyTrayPeek);
    }
    registeredTray_ = false;
    hwnd_ = nullptr;
}

} // namespace litedock
