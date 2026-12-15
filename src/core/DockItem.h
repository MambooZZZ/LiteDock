#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace litedock {

enum class DockItemKind {
    StartMenu,
    PinnedApp,
    Separator,
    RunningApp,
    TrayToggle
};

struct DockItem {
    DockItemKind kind = DockItemKind::PinnedApp;
    std::wstring label;
    std::wstring targetPath;       // Original path (.exe, .lnk, etc.)
    std::wstring resolvedExePath;  // Normalized lowercase target .exe for window matching
    std::wstring aumid;            // Optional AppUserModelID for Win11 UWP/MSIX apps (e.g. Settings)
    std::wstring arguments;
    std::wstring workingDir;
    std::wstring customIconPath;   // Optional override PNG/ICO path

    // Runtime state
    bool isRunning = false;
    bool isFlashing = false;
    bool isExiting = false;        // True while playing smooth close/shrink-out animation
    HWND mostRecentWindow = nullptr; // Topmost Z-order window in this group for initial activation
    std::vector<HWND> windows;     // Stably ordered windows for deterministic cycling & preview cards

    // Animation state (in DIP)
    float currentScale = 1.0f;
    float targetScale = 1.0f;
    float enterProgress = 1.0f;    // 0 -> 1 smooth pop-in animation for newly opened running apps
    float drawAlpha = 1.0f;
    float bounceOffset = 0.0f;
    float bounceTime = -1.0f;      // >= 0 while bounce animation is active
    float bounceDuration = 0.42f;
    float bounceHeight = 10.0f;
    int bounceCount = 2;
    float flashPhase = 0.0f;

    // Layout geometry (computed each frame in window DIP)
    float drawX = 0.0f;
    float drawY = 0.0f;
    float drawSize = 32.0f;
};

} // namespace litedock
