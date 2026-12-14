#pragma once

#include "app/ConfigManager.h"
#include "system/MonitorManager.h"

#include <windows.h>
#include <functional>
#include <vector>

namespace litedock {

class SettingsWindow {
public:
    struct Callbacks {
        std::function<void(bool needGeometryResize)> onConfigChanged;
        std::function<void(bool hideTaskbar)> onTaskbarHideToggled;
        std::function<void()> onPickFlashColor;
        std::function<void()> onPreviewFlash;
        std::function<void()> onOpenConfigFile;
    };

    SettingsWindow() = default;
    ~SettingsWindow();

    // Opens (or focuses if already open) the lightweight settings dialog.
    // Destroyed completely on close -> 0 extra RAM when not open.
    void Show(HINSTANCE hInst, DockConfig* config, Callbacks callbacks);
    void RefreshFromConfig();
    void Close();
    bool IsOpen() const { return hwnd_ != nullptr && IsWindow(hwnd_); }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void CreateControls();
    void SyncControlsFromConfig();
    void UpdateSliderLabels();

    enum ControlId : int {
        IDC_SLIDER_ICON_SIZE = 5001,
        IDC_SLIDER_MAG_SIZE,
        IDC_SLIDER_SPACING,
        IDC_SLIDER_REFLECTION,
        IDC_SLIDER_BOTTOM_OFFSET,
        IDC_SLIDER_X_OFFSET,
        IDC_VAL_ICON_SIZE,
        IDC_VAL_MAG_SIZE,
        IDC_VAL_SPACING,
        IDC_VAL_REFLECTION,
        IDC_VAL_BOTTOM_OFFSET,
        IDC_VAL_X_OFFSET,
        IDC_CHK_REFLECTION,
        IDC_CHK_BACKGROUND,
        IDC_BTN_FLASH_COLOR,
        IDC_BTN_FLASH_PREVIEW,
        IDC_LBL_FLASH_HEX,
        IDC_COMBO_MONITOR,
        IDC_CHK_AUTOSTART,
        IDC_CHK_HIDE_TASKBAR,
        IDC_CHK_AUTOHIDE_MAX,
        IDC_CHK_HIDE_FULLSCREEN,
        IDC_CHK_EDGE_SUMMON,
        IDC_CHK_WIN_D,
        IDC_CHK_PREVIEW,
        IDC_CHK_LOCK_ICONS,
        IDC_BTN_OPEN_JSON,
        IDC_BTN_CLOSE
    };

    HWND hwnd_ = nullptr;
    HINSTANCE hInst_ = nullptr;
    DockConfig* config_ = nullptr; // Non-owning
    Callbacks callbacks_;
    std::vector<MonitorInfoData> monitors_;

    HFONT fontNormal_ = nullptr;
    HFONT fontBold_ = nullptr;
    HBRUSH bgBrush_ = nullptr;
    float scale_ = 1.0f;
    bool syncing_ = false;
};

} // namespace litedock
