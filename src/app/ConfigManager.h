#pragma once

#include "core/DockItem.h"
#include <string>
#include <vector>

namespace litedock {

struct DockConfig {
    // Visual style (matched to user's Nexus profile)
    float iconSize = 32.0f;           // Base icon size (DIP)
    float magnifiedSize = 41.0f;      // Hover peak icon size (DIP)
    float iconSpacing = 17.0f;        // Horizontal spacing between icons (DIP)
    float reflectionRatio = 0.60f;    // 60% vertical mirror reflection
    bool showReflection = true;
    bool showBackground = false;      // Minimalist transparent look by default
    float backgroundAlpha = 0.28f;    // Used when showBackground == true
    std::string flashColor = "#38BDF8"; // Custom #RRGGBB alert glow color for HSHELL_FLASH
    float xOffsetPercent = 0.0f;      // Horizontal offset % from center (0 = true center)
    int bottomEdgeOffset = 0;         // Extra vertical offset from bottom (px)

    // Behavior
    bool autoHideOnMaximized = true;
    bool hideOnFullscreen = true;     // Completely hide Dock & disable edge trigger during fullscreen games/apps
    bool edgeSummonWhenHidden = false;// Do NOT pop up Dock on bottom-edge hover/swipe when hidden by maximized/fullscreen apps
    bool swipeEdgeActivation = true;
    bool keepVisibleOnShowDesktop = true;
    bool singleInstanceLaunch = true;
    bool lockIcons = true;
    bool showRunningApps = true;
    bool showWindowPreview = true;    // Hover live DWM thumbnail preview for running apps
    int monitorIndex = -1;            // -1 = primary monitor, >= 0 = specific display index

    // Taskbar & Tray integration
    bool hideSystemTaskbar = false;   // Toggleable via context menu; safe default while testing alongside Nexus
    int trayAutoRehideMs = 900;       // Auto re-hide taskbar after cursor leaves taskbar

    // Pinned items (StartMenu + PinnedApps)
    std::vector<DockItem> pinnedItems;
};

class ConfigManager {
public:
    explicit ConfigManager(std::wstring configPath);

    bool Load(DockConfig& config);
    bool Save(const DockConfig& config) const;
    bool ImportFromNexusRegistry(DockConfig& config) const;

    const std::wstring& GetConfigPath() const { return configPath_; }

private:
    std::wstring configPath_;

    static void PopulateFallbackItems(DockConfig& config);
    static void ResolveItemExePath(DockItem& item);
};

} // namespace litedock
