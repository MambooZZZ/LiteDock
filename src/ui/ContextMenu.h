#pragma once

#include "app/ConfigManager.h"
#include "core/DockItem.h"
#include <windows.h>

namespace litedock {

enum MenuCommandId : UINT {
    IDM_ITEM_OPEN = 40001,
    IDM_ITEM_RUN_ADMIN,
    IDM_ITEM_REMOVE,
    IDM_TRAY_POPUP,
    IDM_TRAY_PEEK,
    IDM_OPEN_SETTINGS,
    IDM_TOGGLE_AUTOSTART,
    IDM_TOGGLE_HIDE_TASKBAR,
    IDM_TOGGLE_AUTOHIDE_MAX,
    IDM_TOGGLE_HIDE_FULLSCREEN,
    IDM_TOGGLE_EDGE_SUMMON,
    IDM_TOGGLE_WINDOW_PREVIEW,
    IDM_TOGGLE_BACKGROUND,
    IDM_TOGGLE_REFLECTION,
    IDM_TOGGLE_LOCK_ICONS,
    IDM_FLASH_COLOR_AMBER,
    IDM_FLASH_COLOR_CYAN,
    IDM_FLASH_COLOR_GREEN,
    IDM_FLASH_COLOR_PINK,
    IDM_FLASH_COLOR_PURPLE,
    IDM_FLASH_COLOR_WHITE,
    IDM_FLASH_COLOR_CUSTOM,
    IDM_FLASH_PREVIEW,
    IDM_IMPORT_NEXUS,
    IDM_OPEN_CONFIG,
    IDM_EXIT
};

class ContextMenu {
public:
    static UINT Show(HWND ownerHwnd, POINT screenPt, const DockItem* item, const DockConfig& config);
};

} // namespace litedock
