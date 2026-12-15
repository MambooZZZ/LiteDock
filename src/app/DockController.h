#pragma once

#include "app/ConfigManager.h"
#include "core/DockItem.h"
#include "core/EdgeHideManager.h"
#include "core/WindowTracker.h"
#include "system/HotkeyManager.h"
#include "system/MonitorManager.h"
#include "system/TaskbarController.h"
#include "ui/AnimationEngine.h"
#include "ui/DockRenderer.h"
#include "ui/DockWindow.h"
#include "ui/SettingsWindow.h"
#include "ui/WindowPreviewPopup.h"

#include <windows.h>
#include <shellapi.h>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace litedock {

class DockController {
public:
    DockController();
    ~DockController();

    bool Initialize(HINSTANCE hInst);
    void Shutdown();

private:
    LRESULT HandleWindowMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, bool& handled);
    void RebuildDisplayItems();
    void RecalculateWindowGeometry(bool forceRender, bool forceResize = true);
    void StartAnimationLoop();
    void StopAnimationLoop();
    void ResetTransientAnimations();
    void ClearMouseIfCovered();
    void PlaceWindowBehindApps();
    void StepAnimationAndRender(bool forceRender);
    void UpdateAutoHideState();
    void HandleLeftClick(int itemIndex);
    void HandleContextMenu(POINT screenPt, int itemIndex);
    void HandleDropFiles(HDROP hDrop);
    int FindPinnedIndex(const DockItem& snap) const;
    bool AddPinnedFilePath(const std::wstring& wpath);
    void AddAppsViaDialog();
    void PinRunningItem(const DockItem& snap);
    void ChangeItemIconViaDialog(const DockItem& snap);
    void ResetItemIcon(const DockItem& snap);
    void MovePinnedItem(const DockItem& snap, int delta);
    void RemovePinnedItem(const DockItem& snap);
    void SummonFromEdge();
    void HandleShellHook(WPARAM wParam, LPARAM lParam);
    void SyncFlashingFlags();
    void UpdateDragReorder(float xDip);
    void EndDragReorder(bool commit);
    void OpenSettingsWindow();
    void PickCustomFlashColor(int previewItemIndex);
    void TriggerFlashPreview(int previewItemIndex);
    void ShowPreviewForItem(int itemIndex);
    POINT GetItemTopCenterScreenPt(int itemIndex) const;
    POINT GetTrayButtonAnchorScreenPt() const;
    static bool IsShowDesktopActive(HWND ignoreDockHwnd);

    static constexpr UINT_PTR kAnimTimerId = 101;
    static constexpr UINT_PTR kWindowDebounceTimerId = 102;
    static constexpr UINT_PTR kTrayPeekTimerId = 103;
    static constexpr UINT_PTR kSummonHideTimerId = 104;
    static constexpr UINT_PTR kFlashPreviewTimerId = 105;
    static constexpr UINT_PTR kPreviewHoverTimerId = 106;
    static constexpr UINT_PTR kPreviewHideTimerId = 107;
    static constexpr UINT_PTR kFlashClearTimerId = 108;

    HINSTANCE hInst_ = nullptr;
    std::unique_ptr<ConfigManager> configMgr_;
    DockConfig config_;
    MonitorInfoData monitor_;

    DockWindow window_;
    DockRenderer renderer_;
    AnimationEngine animator_;
    WindowTracker windowTracker_;
    EdgeHideManager edgeHide_;
    TaskbarController taskbar_;
    HotkeyManager hotkeys_;
    WindowPreviewPopup previewPopup_;
    SettingsWindow settingsWindow_;

    std::vector<DockItem> displayItems_;
    std::vector<std::wstring> runningOrder_; // Stable order for unpinned running apps (no jumping on click)
    std::unordered_set<HWND> flashingWindows_; // Windows currently flashing for user attention (HSHELL_FLASH)
    std::unordered_map<HWND, ULONGLONG> pendingFlashClear_; // HSHELL_REDRAW (0x0006) clear deadlines (handles FLASHW_STOP)
    std::unordered_map<HWND, ULONGLONG> suppressedRestoreFlash_; // Single-shot Win+D restore flashes awaiting a real 2nd pulse
    ULONGLONG lastLeftDesktopTick_ = 0;

    // Layout dimensions in DIP
    float winWidthDip_ = 400.0f;
    float winHeightDip_ = 96.0f;
    float baselineYDip_ = 64.0f;

    // Interaction & animation state
    bool mouseInside_ = false;
    float mouseXDip_ = -1000.0f;
    float mouseYDip_ = -1000.0f;
    int hoveredIndex_ = -1;
    bool animRunning_ = false;
    LONGLONG perfFreq_ = 0;
    LONGLONG lastAnimQpc_ = 0;

    // Auto-hide & Win+D state
    bool autoHidden_ = false;
    bool fullscreenSuppressed_ = false;
    bool temporarilySummoned_ = false;
    bool dismissSummonOnTimer_ = false;
    bool showingOnDesktop_ = false;
    bool initializedDisplay_ = false;
    bool windowDebouncePending_ = false;

    // In-Dock drag reorder state (for pinned items when unlocked)
    int dragCandidateIndex_ = -1;
    bool isDraggingPinned_ = false;
    float dragStartXDip_ = 0.0f;
    float dragCurrentXDip_ = 0.0f;

    // Temporary 3-second flash color preview index
    int flashPreviewIndex_ = -1;

    // Hover live DWM window preview tracking
    int previewHoverIndex_ = -1;
    int previewActiveIndex_ = -1;
};

} // namespace litedock
