#include "ui/ContextMenu.h"
#include "utils/Win32Helpers.h"

namespace litedock {

UINT ContextMenu::Show(HWND ownerHwnd, POINT screenPt, const DockItem* item, const DockConfig& config) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;

    if (item && item->kind == DockItemKind::StartMenu) {
        AppendMenuW(menu, MF_STRING, IDM_ITEM_OPEN, L"打开开始菜单");
        AppendMenuW(menu, MF_STRING, IDM_ITEM_CHANGE_ICON, L"更换图标...");
        if (!item->customIconPath.empty()) {
            AppendMenuW(menu, MF_STRING, IDM_ITEM_RESET_ICON, L"恢复默认图标");
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    } else if (item && (item->kind == DockItemKind::PinnedApp || item->kind == DockItemKind::RunningApp)) {
        std::wstring openText = item->label.empty() ? L"打开" : (L"打开 / 切换: " + item->label);
        AppendMenuW(menu, MF_STRING, IDM_ITEM_OPEN, openText.c_str());
        if (item->kind == DockItemKind::RunningApp) {
            AppendMenuW(menu, MF_STRING, IDM_ITEM_PIN, L"固定到 Dock");
        }
        if (!item->targetPath.empty()) {
            AppendMenuW(menu, MF_STRING, IDM_ITEM_RUN_ADMIN, L"以管理员身份运行");
        }
        if (item->kind == DockItemKind::PinnedApp) {
            int pinnedIdx = -1;
            for (size_t i = 0; i < config.pinnedItems.size(); ++i) {
                const auto& p = config.pinnedItems[i];
                if (p.kind == DockItemKind::PinnedApp &&
                    ((!item->targetPath.empty() && p.targetPath == item->targetPath && p.arguments == item->arguments) ||
                     (!item->aumid.empty() && _wcsicmp(p.aumid.c_str(), item->aumid.c_str()) == 0))) {
                    pinnedIdx = static_cast<int>(i);
                    break;
                }
            }
            AppendMenuW(menu, MF_STRING, IDM_ITEM_CHANGE_ICON, L"更换图标...");
            if (!item->customIconPath.empty()) {
                AppendMenuW(menu, MF_STRING, IDM_ITEM_RESET_ICON, L"恢复默认图标");
            }
            UINT leftFlags = MF_STRING | (pinnedIdx <= 0 ? MF_GRAYED : 0);
            UINT rightFlags = MF_STRING | (pinnedIdx < 0 || pinnedIdx + 1 >= static_cast<int>(config.pinnedItems.size()) ? MF_GRAYED : 0);
            AppendMenuW(menu, leftFlags, IDM_ITEM_MOVE_LEFT, L"向左移动一位");
            AppendMenuW(menu, rightFlags, IDM_ITEM_MOVE_RIGHT, L"向右移动一位");
            AppendMenuW(menu, MF_STRING, IDM_ITEM_REMOVE, L"从 Dock 移除此图标");
        }
        size_t liveWinCount = 0;
        for (HWND h : item->windows) {
            if (h && IsWindow(h)) ++liveWinCount;
        }
        if (liveWinCount > 0) {
            std::wstring closeText = (liveWinCount > 1)
                                         ? (L"关闭所有窗口 (" + std::to_wstring(liveWinCount) + L")")
                                         : L"关闭窗口";
            AppendMenuW(menu, MF_STRING, IDM_ITEM_CLOSE, closeText.c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }

    AppendMenuW(menu, MF_STRING, IDM_ADD_APP, L"添加应用到 Dock...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, IDM_TRAY_POPUP, L"显示系统托盘内容 (Alt+T)");
    AppendMenuW(menu, MF_STRING, IDM_TRAY_PEEK, L"临时呼出完整系统任务栏");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING, IDM_OPEN_SETTINGS, L"偏好设置...");
    bool hasElevatedTask = IsAutoStartTaskEnabled();
    bool hasLegacyOnly = !hasElevatedTask && IsLegacyAutoStartEnabled();
    const wchar_t* autoStartLabel = hasLegacyOnly
                                        ? L"开机自动启动 (旧版慢速，点击升级免 UAC)"
                                        : L"开机自动启动 (管理员免 UAC)";
    AppendMenuW(menu, MF_STRING | ((hasElevatedTask || hasLegacyOnly) ? MF_CHECKED : 0),
                IDM_TOGGLE_AUTOSTART, autoStartLabel);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(menu, MF_STRING | (config.hideSystemTaskbar ? MF_CHECKED : 0),
                IDM_TOGGLE_HIDE_TASKBAR, L"隐藏 Windows 系统任务栏");
    AppendMenuW(menu, MF_STRING | (config.autoHideOnMaximized ? MF_CHECKED : 0),
                IDM_TOGGLE_AUTOHIDE_MAX, L"最大化窗口时自动隐藏 Dock");
    AppendMenuW(menu, MF_STRING | (config.hideOnFullscreen ? MF_CHECKED : 0),
                IDM_TOGGLE_HIDE_FULLSCREEN, L"全屏/游戏时完全隐藏 (防误触)");
    AppendMenuW(menu, MF_STRING | (config.edgeSummonWhenHidden ? MF_CHECKED : 0),
                IDM_TOGGLE_EDGE_SUMMON, L"隐藏时允许底部边缘唤出 Dock");
    AppendMenuW(menu, MF_STRING | (config.showWindowPreview ? MF_CHECKED : 0),
                IDM_TOGGLE_WINDOW_PREVIEW, L"悬停多窗口实时预览");
    AppendMenuW(menu, MF_STRING | (config.showBackground ? MF_CHECKED : 0),
                IDM_TOGGLE_BACKGROUND, L"显示半透明背景底板");
    AppendMenuW(menu, MF_STRING | (config.showReflection ? MF_CHECKED : 0),
                IDM_TOGGLE_REFLECTION, L"显示图标镜面倒影");
    AppendMenuW(menu, MF_STRING | (config.lockIcons ? MF_CHECKED : 0),
                IDM_TOGGLE_LOCK_ICONS, L"锁定图标位置 (防误拖排序)");

    // Submenu: custom flash alert color
    HMENU colorMenu = CreatePopupMenu();
    if (colorMenu) {
        auto isSameHex = [&](const char* hex) {
            return _stricmp(config.flashColor.c_str(), hex) == 0;
        };
        AppendMenuW(colorMenu, MF_STRING | (isSameHex("#FFAD33") ? MF_CHECKED : 0), IDM_FLASH_COLOR_AMBER, L"暖金琥珀 (#FFAD33)");
        AppendMenuW(colorMenu, MF_STRING | (isSameHex("#38BDF8") ? MF_CHECKED : 0), IDM_FLASH_COLOR_CYAN, L"冰川青蓝 (#38BDF8)");
        AppendMenuW(colorMenu, MF_STRING | (isSameHex("#22C55E") ? MF_CHECKED : 0), IDM_FLASH_COLOR_GREEN, L"翡翠青绿 (#22C55E)");
        AppendMenuW(colorMenu, MF_STRING | (isSameHex("#F472B6") ? MF_CHECKED : 0), IDM_FLASH_COLOR_PINK, L"樱花粉红 (#F472B6)");
        AppendMenuW(colorMenu, MF_STRING | (isSameHex("#A78BFA") ? MF_CHECKED : 0), IDM_FLASH_COLOR_PURPLE, L"丁香柔紫 (#A78BFA)");
        AppendMenuW(colorMenu, MF_STRING | (isSameHex("#FFFFFF") ? MF_CHECKED : 0), IDM_FLASH_COLOR_WHITE, L"极简纯白 (#FFFFFF)");
        AppendMenuW(colorMenu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(colorMenu, MF_STRING, IDM_FLASH_COLOR_CUSTOM, L"自定义调色板...");
        AppendMenuW(colorMenu, MF_STRING, IDM_FLASH_PREVIEW, L"预览闪动效果 (3秒)");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(colorMenu), L"消息闪动颜色");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    HKEY nexusKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\WinSTEP2000\\NeXuS\\Docks", 0, KEY_READ, &nexusKey) == ERROR_SUCCESS) {
        RegCloseKey(nexusKey);
        AppendMenuW(menu, MF_STRING, IDM_IMPORT_NEXUS, L"重新从 Nexus 导入固定图标");
    }
    AppendMenuW(menu, MF_STRING, IDM_OPEN_CONFIG, L"打开配置文件 (config.json)");
    if (!IsProcessElevated()) {
        AppendMenuW(menu, MF_STRING, IDM_RESTART_ADMIN, L"以管理员身份重启 LiteDock");
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"退出 LiteDock (恢复系统任务栏)");

    SetForegroundWindow(ownerHwnd);
    UINT cmd = TrackPopupMenuEx(
        menu,
        TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN,
        screenPt.x, screenPt.y,
        ownerHwnd,
        nullptr);
    PostMessageW(ownerHwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    return cmd;
}

} // namespace litedock
