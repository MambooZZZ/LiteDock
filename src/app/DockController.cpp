#include "app/DockController.h"
#include "core/Launcher.h"
#include "ui/ContextMenu.h"
#include "utils/Logger.h"
#include "utils/Win32Helpers.h"

#include <commdlg.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <unordered_map>
#include <unordered_set>

namespace litedock {

DockController::DockController() = default;

DockController::~DockController() {
    Shutdown();
}

bool DockController::Initialize(HINSTANCE hInst) {
    hInst_ = hInst;
    LARGE_INTEGER freq = {};
    QueryPerformanceFrequency(&freq);
    perfFreq_ = freq.QuadPart > 0 ? freq.QuadPart : 1000;

    std::wstring exeDir = GetExeDirectory();
    Logger::Init(exeDir + L"\\LiteDock.log");

    configMgr_ = std::make_unique<ConfigManager>(exeDir + L"\\config.json");
    configMgr_->Load(config_);

    monitor_ = MonitorManager::GetTargetMonitor(config_.monitorIndex);

    // Compute initial geometry (sit lower near bottom edge like reference screenshot)
    float visibleReflDip = config_.showReflection ? std::min(13.0f, config_.iconSize * config_.reflectionRatio) : 6.0f;
    winHeightDip_ = config_.magnifiedSize + 18.0f + visibleReflDip;
    baselineYDip_ = config_.magnifiedSize + 16.0f;
    winWidthDip_ = 480.0f;

    int wPx = static_cast<int>(std::ceil(winWidthDip_ * monitor_.scale));
    int hPx = static_cast<int>(std::ceil(winHeightDip_ * monitor_.scale));
    int monW = monitor_.monitorRect.right - monitor_.monitorRect.left;
    int xPx = monitor_.monitorRect.left + (monW - wPx) / 2;
    int yPx = monitor_.monitorRect.bottom - hPx - config_.bottomEdgeOffset;

    if (!window_.Create(hInst_, xPx, yPx, wPx, hPx,
                        [this](HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, bool& handled) {
                            return HandleWindowMessage(hwnd, msg, wp, lp, handled);
                        })) {
        return false;
    }

    if (!renderer_.Initialize(window_.Handle(), static_cast<UINT>(wPx), static_cast<UINT>(hPx), monitor_.dpi)) {
        Logger::Error(L"DockRenderer failed to initialize.");
        return false;
    }

    hotkeys_.RegisterDefaults(window_.Handle());

    edgeHide_.Initialize(
        hInst_,
        monitor_.monitorRect,
        config_.swipeEdgeActivation,
        [this]() { SummonFromEdge(); });

    previewPopup_.Initialize(
        hInst_,
        [this](HWND targetHwnd) {
            previewActiveIndex_ = -1;
            Launcher::FocusOrToggleWindow(targetHwnd);
            if (temporarilySummoned_) {
                temporarilySummoned_ = false;
                dismissSummonOnTimer_ = false;
                KillTimer(window_.Handle(), kSummonHideTimerId);
            }
            UpdateAutoHideState();
            if (window_.Handle() && !windowDebouncePending_) {
                windowDebouncePending_ = true;
                SetTimer(window_.Handle(), kWindowDebounceTimerId, 80, nullptr);
            }
        },
        [this](HWND targetHwnd) {
            if (targetHwnd && IsWindow(targetHwnd)) {
                PostMessageW(targetHwnd, WM_CLOSE, 0, 0);
            }
            previewActiveIndex_ = -1;
        },
        [this]() {
            if (window_.Handle()) {
                SetTimer(window_.Handle(), kPreviewHideTimerId, 240, nullptr);
            }
        });

    // Apply configured taskbar visibility
    if (config_.hideSystemTaskbar) {
        taskbar_.SetHideTaskbarEnabled(true);
    }

    // Populate icons & running apps
    RebuildDisplayItems();
    RecalculateWindowGeometry(true);

    // Event-driven window monitoring (zero polling, throttled so rapid game/overlay events can never starve updates)
    windowTracker_.Start(window_.Handle(), [this]() {
        if (window_.Handle() && !windowDebouncePending_) {
            windowDebouncePending_ = true;
            SetTimer(window_.Handle(), kWindowDebounceTimerId, 60, nullptr);
        }
    });

    UpdateAutoHideState();
    return true;
}

void DockController::Shutdown() {
    StopAnimationLoop();
    settingsWindow_.Close();
    previewPopup_.Destroy();
    windowTracker_.Stop();
    hotkeys_.UnregisterAll();
    edgeHide_.Destroy();
    taskbar_.RestoreTaskbar();
    renderer_.Release();
    window_.Destroy();
}

void DockController::RebuildDisplayItems() {
    auto runningGroups = windowTracker_.QueryRunningGroups();

    // Build fast lookup map by stable groupKey
    std::unordered_map<std::wstring, const RunningAppGroup*> groupByKey;
    groupByKey.reserve(runningGroups.size());
    for (const auto& grp : runningGroups) {
        groupByKey[grp.groupKey] = &grp;
    }

    std::vector<DockItem> next;
    next.reserve(config_.pinnedItems.size() + runningGroups.size() + 3);

    std::unordered_set<std::wstring> matchedGroupKeys;

    // 1. Pinned items (with running state merged into pinned shortcuts)
    for (const auto& pinned : config_.pinnedItems) {
        DockItem item = pinned;
        item.isRunning = false;
        item.windows.clear();

        if (item.kind == DockItemKind::PinnedApp && (!item.resolvedExePath.empty() || !item.aumid.empty())) {
            std::wstring itemAumidLower = ToLower(item.aumid);
            std::wstring itemArgsLower = ToLower(item.arguments);
            bool genericChromeLauncher =
                IsChromeExePath(item.resolvedExePath) &&
                itemArgsLower.find(L"--profile-directory") == std::wstring::npos &&
                QueryChromeProfiles().size() >= 2;

            for (const auto& grp : runningGroups) {
                // Only merge primary app windows into the pinned icon; keep auxiliary windows
                // (e.g. WeChat image preview) as their own separate icon on the right!
                if (grp.isAuxiliaryWindow) continue;

                // Multi-profile Chrome: keep user profile windows separate on the right side
                // so the generic pinned Chrome icon acts as the account picker / launcher.
                if (grp.isBrowserProfile) {
                    if (genericChromeLauncher) continue;
                    bool matchProfileAumid = !itemAumidLower.empty() && !grp.aumid.empty() &&
                                             ToLower(grp.aumid) == itemAumidLower;
                    bool matchProfileArgs = !itemArgsLower.empty() && !grp.launchArgs.empty() &&
                                            itemArgsLower.find(ToLower(grp.launchArgs)) != std::wstring::npos;
                    if (!matchProfileAumid && !matchProfileArgs) continue;
                }

                bool matchAumid = !itemAumidLower.empty() && !grp.aumid.empty() &&
                                  ToLower(grp.aumid) == itemAumidLower;
                bool matchExe = !item.resolvedExePath.empty() && !grp.exePathLower.empty() &&
                                grp.exePathLower == item.resolvedExePath;
                if (matchAumid || matchExe) {
                    item.isRunning = true;
                    item.mostRecentWindow = grp.mostRecentWindow;
                    item.windows = grp.windows;
                    if (item.aumid.empty() && !grp.aumid.empty()) {
                        item.aumid = grp.aumid;
                    }
                    matchedGroupKeys.insert(grp.groupKey);
                    break;
                }
            }
        }
        next.push_back(std::move(item));
    }

    // 2. Separator before dynamic running apps / system tray toggle
    DockItem sep;
    sep.kind = DockItemKind::Separator;
    next.push_back(std::move(sep));

    // 3. Unpinned running applications in STABLE first-seen order (with smooth enter & exit animations)
    const bool dockHiddenNow = autoHidden_ || fullscreenSuppressed_;
    bool anyTransitionStarted = false;
    if (config_.showRunningApps) {
        // Index old running items so closed ones can animate smoothly out in-place (only when Dock is visible)
        std::unordered_map<std::wstring, const DockItem*> oldRunningByKey;
        if (!dockHiddenNow) {
            for (const auto& oi : displayItems_) {
                if (oi.kind == DockItemKind::RunningApp && !oi.resolvedExePath.empty()) {
                    oldRunningByKey[oi.resolvedExePath] = &oi;
                }
            }
        }

        // Remove keys that matched a pinned app OR have already finished exiting (or immediately if Dock is hidden)
        runningOrder_.erase(
            std::remove_if(runningOrder_.begin(), runningOrder_.end(), [&](const std::wstring& key) {
                if (matchedGroupKeys.count(key) > 0) return true;
                if (groupByKey.find(key) != groupByKey.end()) return false;
                if (dockHiddenNow) return true;
                auto oldIt = oldRunningByKey.find(key);
                if (oldIt == oldRunningByKey.end()) return true;
                return oldIt->second->isExiting && oldIt->second->enterProgress <= 0.001f;
            }),
            runningOrder_.end());

        // Append newly opened unpinned apps to the right end
        std::unordered_set<std::wstring> existingOrder(runningOrder_.begin(), runningOrder_.end());
        for (const auto& grp : runningGroups) {
            if (matchedGroupKeys.count(grp.groupKey) > 0) continue;
            if (existingOrder.insert(grp.groupKey).second) {
                runningOrder_.push_back(grp.groupKey);
            }
        }

        for (const auto& key : runningOrder_) {
            auto it = groupByKey.find(key);
            if (it != groupByKey.end()) {
                const RunningAppGroup& grp = *it->second;
                DockItem runItem;
                runItem.kind = DockItemKind::RunningApp;
                runItem.label = grp.label;
                runItem.targetPath = grp.originalExePath;
                runItem.resolvedExePath = grp.groupKey; // Store stable groupKey for animation matching
                runItem.aumid = grp.aumid;
                runItem.customIconPath = grp.customIconPath;
                runItem.arguments = grp.launchArgs;
                runItem.isRunning = true;
                runItem.isExiting = false;
                runItem.mostRecentWindow = grp.mostRecentWindow;
                runItem.windows = grp.windows;
                next.push_back(std::move(runItem));
            } else if (!dockHiddenNow) {
                // Keep closed item in-place temporarily so it plays a smooth shrink & fade-out animation
                auto oldIt = oldRunningByKey.find(key);
                if (oldIt != oldRunningByKey.end() && oldIt->second->enterProgress > 0.001f) {
                    DockItem exiting = *oldIt->second;
                    exiting.isExiting = true;
                    exiting.isRunning = false;
                    exiting.mostRecentWindow = nullptr;
                    exiting.windows.clear();
                    anyTransitionStarted = true;
                    next.push_back(std::move(exiting));
                }
            }
        }
    } else {
        runningOrder_.clear();
    }

    // 4. Built-in System Tray popup button
    DockItem trayBtn;
    trayBtn.kind = DockItemKind::TrayToggle;
    trayBtn.label = L"系统托盘 (Alt+T)";
    next.push_back(std::move(trayBtn));

    // Carry over smooth animation states for matching items; trigger pop-in animation for newly opened running apps
    for (auto& ni : next) {
        if (ni.isExiting) continue;
        bool matchedOld = false;
        for (const auto& oi : displayItems_) {
            if (ni.kind == oi.kind &&
                ((ni.kind == DockItemKind::PinnedApp &&
                  ni.targetPath == oi.targetPath &&
                  ni.arguments == oi.arguments &&
                  ni.aumid == oi.aumid) ||
                 (ni.kind == DockItemKind::RunningApp && ni.resolvedExePath == oi.resolvedExePath) ||
                 (ni.kind == DockItemKind::StartMenu) ||
                 (ni.kind == DockItemKind::TrayToggle))) {
                ni.currentScale = oi.currentScale;
                ni.enterProgress = oi.enterProgress;
                ni.drawAlpha = oi.drawAlpha;
                ni.bounceTime = oi.bounceTime;
                ni.bounceOffset = oi.bounceOffset;
                ni.bounceDuration = oi.bounceDuration;
                ni.bounceHeight = oi.bounceHeight;
                ni.bounceCount = oi.bounceCount;
                matchedOld = true;
                if (oi.isExiting && !dockHiddenNow) {
                    anyTransitionStarted = true; // Re-opened mid-exit: smoothly expand back
                }
                break;
            }
        }
        if (!matchedOld && initializedDisplay_ && ni.kind == DockItemKind::RunningApp && !dockHiddenNow) {
            ni.enterProgress = 0.0f;
            ni.drawAlpha = 0.0f;
            anyTransitionStarted = true;
        }
    }

    bool layoutChanged = (next.size() != displayItems_.size());
    if (!layoutChanged) {
        for (size_t i = 0; i < next.size(); ++i) {
            if (next[i].kind != displayItems_[i].kind ||
                next[i].isRunning != displayItems_[i].isRunning ||
                next[i].isExiting != displayItems_[i].isExiting ||
                next[i].targetPath != displayItems_[i].targetPath ||
                next[i].resolvedExePath != displayItems_[i].resolvedExePath ||
                next[i].customIconPath != displayItems_[i].customIconPath) {
                layoutChanged = true;
                break;
            }
        }
    }

    displayItems_ = std::move(next);
    initializedDisplay_ = true;

    // Keep item drawX/drawY positions valid at all times (even when Dock is hidden) so Alt+T tray anchor stays exact
    animator_.Update(displayItems_, config_, winWidthDip_, baselineYDip_, mouseInside_, mouseXDip_, 0.001f);

    SyncFlashingFlags();

    // When parked silently behind a maximized window on the desktop layer, refresh the cached bitmap ONCE
    // whenever the icon list actually changes so Win+D always reveals up-to-date icons on frame 0 (0% idle CPU).
    if (dockHiddenNow && !fullscreenSuppressed_ && window_.IsDesktopAnchored() && window_.IsVisible() && layoutChanged) {
        StepAnimationAndRender(true);
    }

    // If live preview popup is open and its target windows changed or closed externally, sync or dismiss it
    if (previewPopup_.IsVisible()) {
        if (previewActiveIndex_ >= 0 && previewActiveIndex_ < static_cast<int>(displayItems_.size()) &&
            !displayItems_[previewActiveIndex_].isExiting &&
            !displayItems_[previewActiveIndex_].windows.empty()) {
            ShowPreviewForItem(previewActiveIndex_);
        } else {
            previewPopup_.Hide();
            previewActiveIndex_ = -1;
        }
    }

    if (anyTransitionStarted && !dockHiddenNow) {
        StartAnimationLoop();
    }
}

bool DockController::IsShowDesktopActive(HWND ignoreDockHwnd) {
    // Locate the desktop shell window that owns SHELLDLL_DefView (Progman or a raised WorkerW)
    HWND desktopHost = DockWindow::FindDesktopShellHost();
    HWND progman = FindWindowW(L"Progman", nullptr);

    HWND fg = GetForegroundWindow();
    if (fg) {
        if (fg == desktopHost || fg == progman) return true;
        wchar_t cls[64] = {};
        if (GetClassNameW(fg, cls, 64) > 0 &&
            (wcscmp(cls, L"Progman") == 0 || wcscmp(cls, L"WorkerW") == 0)) {
            return true;
        }
    }

    if (!desktopHost) return false;

    // During Win+D ("Show Desktop"), Windows raises desktopHost in Z-order ABOVE all normal user app windows.
    // Walk top-to-bottom: if we hit desktopHost before hitting any non-minimized user app window, Show Desktop is active!
    for (HWND h = GetTopWindow(nullptr); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
        if (h == desktopHost) {
            return true;
        }
        if (h == ignoreDockHwnd) continue;
        if (!IsWindowVisible(h) || IsIconic(h)) continue;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) continue;
        if (ex & WS_EX_TOPMOST) {
            // Never mistake a topmost fullscreen game/app for "Show Desktop"
            if (WindowTracker::IsFullscreenWindowOnMonitor(h, nullptr, ignoreDockHwnd)) {
                return false;
            }
            continue;
        }
        if (WindowTracker::IsUserAppWindow(h, ignoreDockHwnd)) {
            return false; // Found a visible normal app window above the desktop
        }
    }
    return false;
}

void DockController::SyncFlashingFlags() {
    HWND fg = GetForegroundWindow();
    // Prune closed windows or whichever window the user just focused
    for (auto it = flashingWindows_.begin(); it != flashingWindows_.end(); ) {
        if (!IsWindow(*it) || *it == fg) {
            it = flashingWindows_.erase(it);
        } else {
            ++it;
        }
    }

    bool anyFlashing = false;
    for (size_t i = 0; i < displayItems_.size(); ++i) {
        auto& item = displayItems_[i];
        bool flash = (static_cast<int>(i) == flashPreviewIndex_);
        if (!flash && !flashingWindows_.empty() && !item.isExiting) {
            for (HWND hw : item.windows) {
                if (flashingWindows_.count(hw) > 0) {
                    flash = true;
                    break;
                }
            }
        }
        item.isFlashing = flash;
        if (flash) anyFlashing = true;
    }

    if (anyFlashing && !autoHidden_ && !fullscreenSuppressed_) {
        StartAnimationLoop();
    }
}

void DockController::HandleShellHook(WPARAM wParam, LPARAM lParam) {
    HWND target = reinterpret_cast<HWND>(lParam);
    if (!target || target == window_.Handle()) return;

    // HSHELL_REDRAW == 0x0006, HSHELL_FLASH == 0x8006 (HSHELL_REDRAW | HSHELL_HIGHBIT)
    constexpr WPARAM kHshellRedraw = HSHELL_REDRAW;
    constexpr WPARAM kHshellFlash = 0x8006;
    const ULONGLONG now = GetTickCount64();

    if (wParam == kHshellFlash) {
        if (target != GetForegroundWindow() && IsWindow(target)) {
            pendingFlashClear_.erase(target);

            // When leaving Win+D (Show Desktop), Explorer mass-restores background Chromium/Electron windows
            // (Edge, Chrome, Antigravity), which triggers Windows Foreground Lock to start a 7-pulse FlashWindowEx
            // (~530ms ON/OFF period, ~1060ms between ON pulses) on the background restored windows.
            // If a window's flash sequence begins inside the 600ms post-Win+D restore burst, silently swallow
            // the entire continuous pulse train (sliding 1600ms window); once silent for >1600ms, suppression
            // expires automatically so any future genuine alert lights up immediately!
            auto supIt = suppressedRestoreFlash_.find(target);
            if (supIt != suppressedRestoreFlash_.end()) {
                if ((now - supIt->second) < 1600) {
                    supIt->second = now;
                    return;
                }
                suppressedRestoreFlash_.erase(supIt);
            }
            bool inDesktopRestoreBurst = (lastLeftDesktopTick_ != 0 && (now - lastLeftDesktopTick_) < 600);
            if (inDesktopRestoreBurst && flashingWindows_.count(target) == 0) {
                suppressedRestoreFlash_[target] = now;
                return;
            }

            flashingWindows_.insert(target);
            SyncFlashingFlags();
            if (!autoHidden_ && !fullscreenSuppressed_) {
                StepAnimationAndRender(true);
            }
        }
    } else if (wParam == kHshellRedraw) {
        // Real FlashWindowEx alternates 0x8006 (ON) and 0x0006 (OFF) every ~500ms, then ends on 0x8006 until
        // FLASHW_STOP (which sends a final 0x0006 with no subsequent 0x8006). Keep suppressedRestoreFlash_
        // intact across OFF pulses, and also seed suppression if a Win+D background restore begins on the
        // 0x0006 OFF phase (so its first 0x8006 arriving ~530ms later is always caught with >1000ms margin!).
        bool inDesktopRestoreBurst = (lastLeftDesktopTick_ != 0 && (now - lastLeftDesktopTick_) < 600);
        if (inDesktopRestoreBurst && target != GetForegroundWindow() && flashingWindows_.count(target) == 0) {
            suppressedRestoreFlash_[target] = now;
        }
        if (flashingWindows_.count(target) > 0 && window_.Handle()) {
            pendingFlashClear_[target] = now + 800;
            SetTimer(window_.Handle(), kFlashClearTimerId, 820, nullptr);
        }
    } else if (wParam == HSHELL_WINDOWACTIVATED ||
               wParam == HSHELL_RUDEAPPACTIVATED ||
               wParam == HSHELL_WINDOWDESTROYED) {
        if ((wParam == HSHELL_WINDOWACTIVATED || wParam == HSHELL_RUDEAPPACTIVATED) && showingOnDesktop_) {
            // Immediately record the exact millisecond we leave Win+D (before the 60ms debounce timer runs)
            // so background Chromium restore flashes arriving 8-20ms later are caught on pulse #1!
            lastLeftDesktopTick_ = now;
        }
        pendingFlashClear_.erase(target);
        suppressedRestoreFlash_.erase(target);
        if (flashingWindows_.erase(target) > 0) {
            SyncFlashingFlags();
            if (!autoHidden_ && !fullscreenSuppressed_) {
                StepAnimationAndRender(true);
            }
        }
    }
}

void DockController::UpdateDragReorder(float xDip) {
    if (!isDraggingPinned_ || dragCandidateIndex_ < 0 ||
        dragCandidateIndex_ >= static_cast<int>(config_.pinnedItems.size()) ||
        dragCandidateIndex_ >= static_cast<int>(displayItems_.size())) {
        return;
    }

    dragCurrentXDip_ = xDip;
    const int pinnedCount = static_cast<int>(config_.pinnedItems.size());

    // Swap left if cursor crosses previous pinned icon's center
    while (dragCandidateIndex_ > 0) {
        const auto& prev = displayItems_[dragCandidateIndex_ - 1];
        float prevCenter = prev.drawX + prev.drawSize * 0.5f;
        if (dragCurrentXDip_ < prevCenter) {
            std::swap(config_.pinnedItems[dragCandidateIndex_], config_.pinnedItems[dragCandidateIndex_ - 1]);
            std::swap(displayItems_[dragCandidateIndex_], displayItems_[dragCandidateIndex_ - 1]);
            --dragCandidateIndex_;
            animator_.Update(displayItems_, config_, winWidthDip_, baselineYDip_, false, -1000.0f, 0.016f);
        } else {
            break;
        }
    }

    // Swap right if cursor crosses next pinned icon's center
    while (dragCandidateIndex_ + 1 < pinnedCount &&
           dragCandidateIndex_ + 1 < static_cast<int>(displayItems_.size())) {
        const auto& next = displayItems_[dragCandidateIndex_ + 1];
        float nextCenter = next.drawX + next.drawSize * 0.5f;
        if (dragCurrentXDip_ > nextCenter) {
            std::swap(config_.pinnedItems[dragCandidateIndex_], config_.pinnedItems[dragCandidateIndex_ + 1]);
            std::swap(displayItems_[dragCandidateIndex_], displayItems_[dragCandidateIndex_ + 1]);
            ++dragCandidateIndex_;
            animator_.Update(displayItems_, config_, winWidthDip_, baselineYDip_, false, -1000.0f, 0.016f);
        } else {
            break;
        }
    }

    StepAnimationAndRender(true);
}

void DockController::EndDragReorder(bool commit) {
    if (!isDraggingPinned_) {
        dragCandidateIndex_ = -1;
        return;
    }
    isDraggingPinned_ = false;
    dragCandidateIndex_ = -1;
    if (GetCapture() == window_.Handle()) {
        ReleaseCapture();
    }
    if (commit) {
        configMgr_->Save(config_);
    }
    if (!autoHidden_ && !fullscreenSuppressed_) {
        StepAnimationAndRender(true);
    }
}

void DockController::RecalculateWindowGeometry(bool forceRender, bool forceResize) {
    MonitorInfoData newMon = MonitorManager::GetTargetMonitor(config_.monitorIndex);
    bool monChanged = (newMon.handle != monitor_.handle) ||
                      (newMon.dpi != monitor_.dpi) ||
                      (newMon.monitorRect.left != monitor_.monitorRect.left) ||
                      (newMon.monitorRect.right != monitor_.monitorRect.right) ||
                      (newMon.monitorRect.bottom != monitor_.monitorRect.bottom);
    monitor_ = newMon;

    float visibleReflDip = config_.showReflection ? std::min(13.0f, config_.iconSize * config_.reflectionRatio) : 6.0f;
    float desiredHeightDip = config_.magnifiedSize + 18.0f + visibleReflDip;
    baselineYDip_ = config_.magnifiedSize + 16.0f;

    float neededW = AnimationEngine::ComputeMaxWidthDip(displayItems_, config_);
    float maxScreenDip = static_cast<float>(monitor_.monitorRect.right - monitor_.monitorRect.left) / monitor_.scale;

    // Keep generous horizontal transparent headroom (+280 DIP) so adding/removing running apps
    // NEVER triggers window Resize / MoveAndResize / IconCache rebuild -> zero frame jitter!
    bool needWidthGrow = (neededW > winWidthDip_ - 20.0f) && (winWidthDip_ < maxScreenDip - 1.0f);
    bool needHeightChange = std::abs(desiredHeightDip - winHeightDip_) > 0.5f;

    if (!forceResize && !monChanged && !needWidthGrow && !needHeightChange) {
        if (forceRender) {
            StepAnimationAndRender(true);
        }
        return;
    }

    winHeightDip_ = desiredHeightDip;
    float paddedW = std::max(neededW + 280.0f, 1100.0f);
    winWidthDip_ = std::min(paddedW, maxScreenDip);

    int wPx = std::max(1, static_cast<int>(std::ceil(winWidthDip_ * monitor_.scale)));
    int hPx = std::max(1, static_cast<int>(std::ceil(winHeightDip_ * monitor_.scale)));
    int monW = monitor_.monitorRect.right - monitor_.monitorRect.left;

    int offsetX = static_cast<int>(std::round(monW * (config_.xOffsetPercent / 100.0f) * 0.5f));
    int xPx = monitor_.monitorRect.left + (monW - wPx) / 2 + offsetX;
    xPx = std::clamp(xPx, static_cast<int>(monitor_.monitorRect.left),
                     std::max(static_cast<int>(monitor_.monitorRect.left), static_cast<int>(monitor_.monitorRect.right) - wPx));

    // When the Windows taskbar is visibly shown (and not just peeking) on the SAME monitor (primary or secondary),
    // sit cleanly above its actual top edge; when hidden, sit flush against the physical bottom edge.
    int anchorBottom = monitor_.monitorRect.bottom;
    if (!config_.hideSystemTaskbar && !taskbar_.IsPeeking()) {
        struct BarCheck {
            HMONITOR targetMon;
            LONG monTop;
            LONG monBottom;
            int bestTop;
        } bc{monitor_.handle, monitor_.monitorRect.top, monitor_.monitorRect.bottom, anchorBottom};

        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<BarCheck*>(lp);
            if (!IsWindowVisible(h)) return TRUE;
            wchar_t cls[64] = {};
            if (GetClassNameW(h, cls, 64) <= 0) return TRUE;
            if (wcscmp(cls, L"Shell_TrayWnd") != 0 && wcscmp(cls, L"Shell_SecondaryTrayWnd") != 0) {
                return TRUE;
            }
            if (c->targetMon && MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != c->targetMon) {
                return TRUE;
            }
            RECT barRc = {};
            if (GetWindowRect(h, &barRc) &&
                barRc.top > c->monTop + 100 &&
                barRc.top < c->monBottom &&
                barRc.top < c->bestTop) {
                c->bestTop = barRc.top;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&bc));
        anchorBottom = bc.bestTop;
    }
    int yPx = anchorBottom - hPx - config_.bottomEdgeOffset;

    bool shouldBeTopMost = temporarilySummoned_ || (showingOnDesktop_ && !window_.IsDesktopAnchored());
    window_.MoveAndResize(xPx, yPx, wPx, hPx, shouldBeTopMost);
    if (!shouldBeTopMost && window_.IsVisible()) {
        if (!config_.keepVisibleOnShowDesktop || !window_.SetDesktopAnchored(!showingOnDesktop_)) {
            PlaceWindowBehindApps();
        }
    }
    renderer_.Resize(static_cast<UINT>(wPx), static_cast<UINT>(hPx), monitor_.dpi);
    edgeHide_.UpdateMonitorRect(monitor_.monitorRect);

    if (forceRender) {
        StepAnimationAndRender(true);
    }
}

void DockController::StartAnimationLoop() {
    if (animRunning_ || !window_.Handle()) return;
    animRunning_ = true;
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    lastAnimQpc_ = now.QuadPart;
    SetTimer(window_.Handle(), kAnimTimerId, 10, nullptr);
}

void DockController::StopAnimationLoop() {
    if (!animRunning_) return;
    animRunning_ = false;
    if (window_.Handle()) {
        KillTimer(window_.Handle(), kAnimTimerId);
    }
}

void DockController::ResetTransientAnimations() {
    if (isDraggingPinned_) {
        EndDragReorder(true);
    }
    dragCandidateIndex_ = -1;
    mouseInside_ = false;
    mouseXDip_ = -1000.0f;
    mouseYDip_ = -1000.0f;
    hoveredIndex_ = -1;
    previewHoverIndex_ = -1;
    previewActiveIndex_ = -1;
    for (auto& item : displayItems_) {
        item.currentScale = 1.0f;
        item.targetScale = 1.0f;
        item.bounceTime = -1.0f;
        item.bounceOffset = 0.0f;
        if (item.isExiting) {
            item.enterProgress = 0.0f;
            item.drawAlpha = 0.0f;
        } else {
            item.enterProgress = 1.0f;
            item.drawAlpha = 1.0f;
        }
    }
}

void DockController::ClearMouseIfCovered() {
    HWND dockHwnd = window_.Handle();
    if (!dockHwnd || !mouseInside_) return;
    POINT pt = {};
    if (GetCursorPos(&pt) && WindowFromPoint(pt) != dockHwnd) {
        mouseInside_ = false;
        mouseXDip_ = -1000.0f;
        mouseYDip_ = -1000.0f;
        hoveredIndex_ = -1;
        previewHoverIndex_ = -1;
        KillTimer(dockHwnd, kPreviewHoverTimerId);
        previewPopup_.Hide();
        previewActiveIndex_ = -1;
        StartAnimationLoop();
    }
}

void DockController::PlaceWindowBehindApps() {
    HWND dockHwnd = window_.Handle();
    if (!dockHwnd) return;

    // Locate the desktop shell window (Progman or WorkerW owning SHELLDLL_DefView)
    HWND desktopHost = DockWindow::FindDesktopShellHost();

    // Find the bottommost visible non-topmost normal user app window above the desktop layer
    HWND lastNormalApp = nullptr;
    for (HWND h = GetTopWindow(nullptr); h != nullptr; h = GetWindow(h, GW_HWNDNEXT)) {
        if (desktopHost && h == desktopHost) break;
        if (h == dockHwnd) continue;
        if (!IsWindowVisible(h) || IsIconic(h)) continue;
        LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
        if (ex & (WS_EX_TOPMOST | WS_EX_TOOLWINDOW)) continue;
        if (WindowTracker::IsUserAppWindow(h, dockHwnd)) {
            lastNormalApp = h;
        }
    }

    // First strip WS_EX_TOPMOST if set (attach thread input so Windows Foreground Lock never blocks demotion)
    LONG_PTR dockEx = GetWindowLongPtrW(dockHwnd, GWL_EXSTYLE);
    if (dockEx & WS_EX_TOPMOST) {
        HWND fg = GetForegroundWindow();
        DWORD fgTid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        DWORD curTid = GetCurrentThreadId();
        bool attached = (fgTid != 0 && fgTid != curTid) ? (AttachThreadInput(curTid, fgTid, TRUE) != FALSE) : false;
        SetWindowPos(dockHwnd, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        if (attached) AttachThreadInput(curTid, fgTid, FALSE);
    }

    // Insert strictly below the bottommost visible normal app window (guaranteed above desktop wallpaper)
    if (lastNormalApp && GetWindow(lastNormalApp, GW_HWNDNEXT) != dockHwnd) {
        SetWindowPos(dockHwnd, lastNormalApp, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    // If a newly opened app window now covers the stationary cursor, clear mouseInside_ without waiting for mouse move
    ClearMouseIfCovered();
}

void DockController::StepAnimationAndRender(bool forceRender) {
    LARGE_INTEGER now = {};
    QueryPerformanceCounter(&now);
    float dt = 0.016f;
    if (lastAnimQpc_ > 0 && perfFreq_ > 0) {
        dt = static_cast<float>(now.QuadPart - lastAnimQpc_) / static_cast<float>(perfFreq_);
    }
    lastAnimQpc_ = now.QuadPart;

    bool stillAnimating = animator_.Update(
        displayItems_, config_, winWidthDip_, baselineYDip_,
        mouseInside_, mouseXDip_, dt);

    // Purge any closed running apps whose exit animation has finished
    bool purgedExited = false;
    for (auto it = displayItems_.begin(); it != displayItems_.end(); ) {
        if (it->isExiting && it->enterProgress <= 0.001f) {
            std::wstring key = it->resolvedExePath;
            runningOrder_.erase(std::remove(runningOrder_.begin(), runningOrder_.end(), key), runningOrder_.end());
            it = displayItems_.erase(it);
            purgedExited = true;
        } else {
            ++it;
        }
    }
    if (purgedExited) {
        stillAnimating = animator_.Update(
            displayItems_, config_, winWidthDip_, baselineYDip_,
            mouseInside_, mouseXDip_, 0.001f);
    }

    hoveredIndex_ = mouseInside_ ? AnimationEngine::HitTest(displayItems_, mouseXDip_, mouseYDip_) : -1;

    if (forceRender || stillAnimating || mouseInside_ || purgedExited || isDraggingPinned_) {
        renderer_.Render(
            displayItems_, config_, baselineYDip_, hoveredIndex_, taskbar_.IsPeeking(),
            isDraggingPinned_ ? dragCandidateIndex_ : -1, dragCurrentXDip_);
    }

    if (stillAnimating && !autoHidden_ && !fullscreenSuppressed_) {
        StartAnimationLoop();
    } else if (!stillAnimating && !isDraggingPinned_) {
        StopAnimationLoop();
    }
}

void DockController::UpdateAutoHideState() {
    if (!window_.Handle()) return;

    // 1. Highest priority: completely suppress Dock and bottom edge trigger during fullscreen games/apps
    bool hasFullscreen = config_.hideOnFullscreen &&
                         windowTracker_.HasFullscreenAppOnMonitor(monitor_.handle);
    if (hasFullscreen) {
        fullscreenSuppressed_ = true;
        if (showingOnDesktop_) {
        lastLeftDesktopTick_ = GetTickCount64();
    }
    showingOnDesktop_ = false;
        autoHidden_ = true;
        temporarilySummoned_ = false;
        dismissSummonOnTimer_ = false;
        KillTimer(window_.Handle(), kSummonHideTimerId);
        KillTimer(window_.Handle(), kPreviewHoverTimerId);
        KillTimer(window_.Handle(), kPreviewHideTimerId);
        previewPopup_.Hide();
        StopAnimationLoop();
        ResetTransientAnimations();
        edgeHide_.SetTriggerActive(false);
        window_.SetVisible(false, false);
        return;
    }

    bool wasFullscreenSuppressed = fullscreenSuppressed_;
    fullscreenSuppressed_ = false;

    bool showDesktop = config_.keepVisibleOnShowDesktop && IsShowDesktopActive(window_.Handle());

    if (showDesktop) {
        // When anchored as an owned window of Progman/WorkerW (desktop shell host), Windows raises and lowers
        // LiteDock ATOMICALLY in the exact same kernel/DWM frame as the desktop on Win+D -> 0ms latency, zero blink!
        bool wasHidden = autoHidden_ || wasFullscreenSuppressed || !window_.IsVisible();
        showingOnDesktop_ = true;
        autoHidden_ = false;
        temporarilySummoned_ = false;
        dismissSummonOnTimer_ = false;
        edgeHide_.SetTriggerActive(false);

        if (wasHidden) {
            SyncFlashingFlags();
            StepAnimationAndRender(true);
        }
        if (!window_.SetDesktopAnchored(false)) {
            // Fallback only if desktop shell host is unavailable
            window_.SetVisible(true, true);
        }
        if (!wasHidden) {
            SyncFlashingFlags();
        }
        return;
    }

    if (showingOnDesktop_) {
        lastLeftDesktopTick_ = GetTickCount64();
    }
    showingOnDesktop_ = false;

    bool hasMaximized = config_.autoHideOnMaximized &&
                        windowTracker_.HasMaximizedWindowOnMonitor(monitor_.handle);

    // Hide unconditionally when a maximized window is active unless explicitly edge-summoned.
    // When keepVisibleOnShowDesktop is enabled, keep Dock parked on the desktop shell layer (strictly behind
    // every maximized/normal app, 100% click-proof, 0% idle CPU) so Win+D reveals it atomically on frame 0!
    if (hasMaximized && !temporarilySummoned_) {
        bool enteringHidden = !autoHidden_ || wasFullscreenSuppressed || !window_.IsVisible();
        autoHidden_ = true;
        KillTimer(window_.Handle(), kPreviewHoverTimerId);
        KillTimer(window_.Handle(), kPreviewHideTimerId);
        previewPopup_.Hide();
        StopAnimationLoop();
        ResetTransientAnimations();

        if (config_.keepVisibleOnShowDesktop && DockWindow::FindDesktopShellHost() != nullptr) {
            if (enteringHidden) {
                // Paint one crisp resting frame while tucked behind the maximized app (zero stale bounce/hover!)
                StepAnimationAndRender(true);
            }
            window_.SetDesktopAnchored(true);
        } else if (enteringHidden || window_.IsVisible()) {
            window_.SetVisible(false, false);
        }
        // Only activate the bottom-edge trigger if explicitly enabled in config (disabled by default)
        edgeHide_.SetTriggerActive(config_.edgeSummonWhenHidden);
    } else if (!hasMaximized) {
        bool wasHidden = autoHidden_ || wasFullscreenSuppressed || !window_.IsVisible();
        temporarilySummoned_ = false;
        dismissSummonOnTimer_ = false;
        edgeHide_.SetTriggerActive(false);
        if (wasHidden) {
            autoHidden_ = false;
            SyncFlashingFlags();
            StepAnimationAndRender(true);
        }
        if (config_.keepVisibleOnShowDesktop && window_.SetDesktopAnchored(true)) {
            ClearMouseIfCovered();
        } else {
            if (wasHidden) {
                window_.SetVisible(true, false);
            }
            PlaceWindowBehindApps();
        }
    }
}

void DockController::SummonFromEdge() {
    if (!window_.Handle()) return;
    if (!config_.edgeSummonWhenHidden) {
        edgeHide_.SetTriggerActive(false);
        return;
    }
    if (config_.hideOnFullscreen && windowTracker_.HasFullscreenAppOnMonitor(monitor_.handle)) {
        UpdateAutoHideState();
        return;
    }
    autoHidden_ = false;
    temporarilySummoned_ = true;
    dismissSummonOnTimer_ = false;
    edgeHide_.SetTriggerActive(false);
    window_.SetVisible(true, true);
    SyncFlashingFlags();
    StepAnimationAndRender(true);
    // If cursor doesn't enter Dock within 1.8s, hide it back
    SetTimer(window_.Handle(), kSummonHideTimerId, 1800, nullptr);
}

POINT DockController::GetTrayButtonAnchorScreenPt() const {
    POINT pt = {};
    if (window_.Handle()) {
        for (const auto& item : displayItems_) {
            if (item.kind == DockItemKind::TrayToggle) {
                pt.x = static_cast<LONG>(std::round((item.drawX + item.drawSize * 0.5f) * monitor_.scale));
                pt.y = static_cast<LONG>(std::round(item.drawY * monitor_.scale));
                ClientToScreen(window_.Handle(), &pt);
                if (autoHidden_ || fullscreenSuppressed_ || !window_.IsVisible()) {
                    // When triggered via Alt+T while Dock is hidden/behind maximized apps, anchor neatly near bottom edge
                    pt.y = monitor_.monitorRect.bottom - static_cast<LONG>(std::round(8.0f * monitor_.scale));
                }
                return pt;
            }
        }
        RECT rc = {};
        if (GetWindowRect(window_.Handle(), &rc)) {
            pt.x = rc.right - 24;
            pt.y = rc.top;
            return pt;
        }
    }
    pt.x = monitor_.monitorRect.right - 140;
    pt.y = monitor_.monitorRect.bottom - 60;
    return pt;
}

POINT DockController::GetItemTopCenterScreenPt(int itemIndex) const {
    POINT pt = {};
    if (window_.Handle() && itemIndex >= 0 && itemIndex < static_cast<int>(displayItems_.size())) {
        const auto& item = displayItems_[itemIndex];
        pt.x = static_cast<LONG>(std::round((item.drawX + item.drawSize * 0.5f) * monitor_.scale));
        pt.y = static_cast<LONG>(std::round(item.drawY * monitor_.scale));
        ClientToScreen(window_.Handle(), &pt);
        return pt;
    }
    return GetTrayButtonAnchorScreenPt();
}

void DockController::ShowPreviewForItem(int itemIndex) {
    if (!config_.showWindowPreview || isDraggingPinned_ || taskbar_.IsPeeking()) return;
    if (itemIndex < 0 || itemIndex >= static_cast<int>(displayItems_.size())) {
        previewPopup_.Hide();
        previewActiveIndex_ = -1;
        return;
    }
    const auto& item = displayItems_[itemIndex];
    if (item.isExiting || item.windows.empty()) {
        previewPopup_.Hide();
        previewActiveIndex_ = -1;
        return;
    }

    POINT anchor = GetItemTopCenterScreenPt(itemIndex);
    previewPopup_.ShowForWindows(item.windows, anchor, monitor_.monitorRect, monitor_.scale);
    previewActiveIndex_ = previewPopup_.IsVisible() ? itemIndex : -1;
}

void DockController::TriggerFlashPreview(int previewItemIndex) {
    if (displayItems_.empty()) return;
    int idx = previewItemIndex;
    if (idx < 0 || idx >= static_cast<int>(displayItems_.size()) ||
        displayItems_[idx].kind == DockItemKind::Separator) {
        idx = (displayItems_.size() > 1) ? 1 : 0;
    }
    flashPreviewIndex_ = idx;
    SyncFlashingFlags();
    SetTimer(window_.Handle(), kFlashPreviewTimerId, 3000, nullptr);
    StepAnimationAndRender(true);
}

void DockController::PickCustomFlashColor(int previewItemIndex) {
    static COLORREF customPalette[16] = {
        RGB(255, 173, 51), RGB(56, 189, 248), RGB(34, 197, 94), RGB(244, 114, 182),
        RGB(167, 139, 250), RGB(255, 255, 255), RGB(239, 68, 68), RGB(250, 204, 21),
        RGB(45, 212, 191), RGB(99, 102, 241), RGB(251, 146, 60), RGB(192, 132, 252),
        RGB(74, 222, 128), RGB(96, 165, 250), RGB(248, 113, 113), RGB(226, 232, 240)
    };
    unsigned int r = 255, g = 173, b = 51;
    if (config_.flashColor.size() == 7 && config_.flashColor[0] == '#') {
        sscanf_s(config_.flashColor.c_str() + 1, "%02x%02x%02x", &r, &g, &b);
    }
    CHOOSECOLORW cc = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = nullptr;
    cc.lpCustColors = customPalette;
    cc.rgbResult = RGB(r, g, b);
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        char buf[16] = {};
        sprintf_s(buf, "#%02X%02X%02X",
                  static_cast<unsigned>(GetRValue(cc.rgbResult)),
                  static_cast<unsigned>(GetGValue(cc.rgbResult)),
                  static_cast<unsigned>(GetBValue(cc.rgbResult)));
        config_.flashColor = buf;
        configMgr_->Save(config_);
        TriggerFlashPreview(previewItemIndex);
        settingsWindow_.RefreshFromConfig();
    }
}

void DockController::OpenSettingsWindow() {
    previewPopup_.Hide();
    previewActiveIndex_ = -1;

    SettingsWindow::Callbacks cb;
    cb.onConfigChanged = [this](bool needGeometryResize) {
        configMgr_->Save(config_);
        if (needGeometryResize) {
            RecalculateWindowGeometry(true, true);
        } else {
            StepAnimationAndRender(true);
        }
        UpdateAutoHideState();
    };
    cb.onTaskbarHideToggled = [this](bool hideTaskbar) {
        config_.hideSystemTaskbar = hideTaskbar;
        taskbar_.SetHideTaskbarEnabled(config_.hideSystemTaskbar);
        configMgr_->Save(config_);
        RecalculateWindowGeometry(true, true);
    };
    cb.onPickFlashColor = [this]() {
        PickCustomFlashColor(1);
    };
    cb.onPreviewFlash = [this]() {
        TriggerFlashPreview(1);
    };
    cb.onOpenConfigFile = [this]() {
        ShellExecuteW(nullptr, L"open", configMgr_->GetConfigPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    };

    settingsWindow_.Show(hInst_, &config_, std::move(cb));
}

void DockController::HandleLeftClick(int itemIndex) {
    previewPopup_.Hide();
    previewActiveIndex_ = -1;
    KillTimer(window_.Handle(), kPreviewHoverTimerId);

    if (itemIndex < 0 || itemIndex >= static_cast<int>(displayItems_.size())) return;

    // Copy item by value before any shell/tray call that may pump messages and mutate displayItems_
    const DockItem itemCopy = displayItems_[itemIndex];

    if (itemCopy.kind == DockItemKind::TrayToggle) {
        AnimationEngine::TriggerBounce(displayItems_[itemIndex], false);
        StartAnimationLoop();
        POINT anchor = GetTrayButtonAnchorScreenPt();
        taskbar_.ToggleTrayPopup(anchor, config_.trayAutoRehideMs);
        SetTimer(window_.Handle(), kTrayPeekTimerId, 150, nullptr);
        StepAnimationAndRender(true);
        return;
    }

    // Multi-profile Chrome pinned launcher:
    // - If Chrome's native Profile Picker window (SystemProfile) is already open, focus it.
    // - Otherwise launch chrome.exe with "--source-shortcut-location=start-menu", which reliably
    //   opens Chrome's native "Who's using Chrome?" Profile Picker even while other profiles are running!
    if (itemCopy.kind == DockItemKind::PinnedApp &&
        IsChromeExePath(itemCopy.resolvedExePath) &&
        ToLower(itemCopy.arguments).find(L"--profile-directory") == std::wstring::npos &&
        itemCopy.windows.empty() &&
        QueryChromeProfiles().size() >= 2) {
        DockItem pickerLaunch = itemCopy;
        pickerLaunch.aumid.clear();
        // If pinned via a .lnk shortcut, invoke the resolved chrome.exe directly so lpParameters is honored
        std::wstring targetLower = NormalizePathLower(pickerLaunch.targetPath);
        if (targetLower.size() > 4 && targetLower.substr(targetLower.size() - 4) == L".lnk" &&
            !pickerLaunch.resolvedExePath.empty()) {
            pickerLaunch.targetPath = pickerLaunch.resolvedExePath;
        }
        if (ToLower(pickerLaunch.arguments).find(L"--source-shortcut-location") == std::wstring::npos) {
            if (!pickerLaunch.arguments.empty()) pickerLaunch.arguments += L" ";
            pickerLaunch.arguments += L"--source-shortcut-location=start-menu";
        }
        Launcher::LaunchNewInstance(pickerLaunch, false);
        if (itemIndex >= 0 && itemIndex < static_cast<int>(displayItems_.size())) {
            AnimationEngine::TriggerBounce(displayItems_[itemIndex], true);
        }
        StartAnimationLoop();
        StepAnimationAndRender(true);
        if (temporarilySummoned_) {
            dismissSummonOnTimer_ = true;
            SetTimer(window_.Handle(), kSummonHideTimerId, 180, nullptr);
        }
        return;
    }

    bool launchedNew = Launcher::ActivateOrLaunch(itemCopy, config_.singleInstanceLaunch);
    if (itemIndex >= 0 && itemIndex < static_cast<int>(displayItems_.size())) {
        AnimationEngine::TriggerBounce(displayItems_[itemIndex], launchedNew);
    }
    StartAnimationLoop();
    StepAnimationAndRender(true);

    if (itemCopy.kind != DockItemKind::StartMenu) {
        if (temporarilySummoned_) {
            dismissSummonOnTimer_ = true;
            SetTimer(window_.Handle(), kSummonHideTimerId, 180, nullptr);
        } else if (!launchedNew) {
            // Existing window was focused/restored: re-evaluate auto-hide/Z-order immediately and after async restore settles
            UpdateAutoHideState();
            if (window_.Handle() && !windowDebouncePending_) {
                windowDebouncePending_ = true;
                SetTimer(window_.Handle(), kWindowDebounceTimerId, 80, nullptr);
            }
        }
    }
}

void DockController::HandleContextMenu(POINT screenPt, int itemIndex) {
    previewPopup_.Hide();
    previewActiveIndex_ = -1;
    KillTimer(window_.Handle(), kPreviewHoverTimerId);

    // Snapshot clicked item by value so background RebuildDisplayItems() during TrackPopupMenuEx never dangles!
    bool hasTarget = (itemIndex >= 0 && itemIndex < static_cast<int>(displayItems_.size()));
    DockItem targetCopy;
    if (hasTarget) {
        targetCopy = displayItems_[itemIndex];
    }

    // Detach desktop owner BEFORE ContextMenu::Show calls SetForegroundWindow(dockHwnd);
    // otherwise Windows permanently poisons GetLastActivePopup(Progman) = dockHwnd and steals focus on Win+D!
    bool wasAnchored = window_.IsDesktopAnchored();
    if (wasAnchored) {
        window_.DetachDesktopOwner();
    }
    UINT cmd = ContextMenu::Show(window_.Handle(), screenPt, hasTarget ? &targetCopy : nullptr, config_);
    if (!temporarilySummoned_ && !fullscreenSuppressed_) {
        UpdateAutoHideState();
    }
    if (cmd == 0) return;

    switch (cmd) {
        case IDM_ITEM_OPEN:
            if (hasTarget && itemIndex < static_cast<int>(displayItems_.size())) {
                HandleLeftClick(itemIndex);
            }
            break;
        case IDM_ITEM_RUN_ADMIN:
            if (hasTarget) {
                Launcher::LaunchNewInstance(targetCopy, true);
                if (itemIndex >= 0 && itemIndex < static_cast<int>(displayItems_.size())) {
                    AnimationEngine::TriggerBounce(displayItems_[itemIndex], true);
                    StartAnimationLoop();
                }
            }
            break;
        case IDM_ITEM_PIN:
            if (hasTarget && targetCopy.kind == DockItemKind::RunningApp) {
                PinRunningItem(targetCopy);
            }
            break;
        case IDM_ITEM_CHANGE_ICON:
            if (hasTarget && (targetCopy.kind == DockItemKind::PinnedApp || targetCopy.kind == DockItemKind::StartMenu)) {
                ChangeItemIconViaDialog(targetCopy);
            }
            break;
        case IDM_ITEM_RESET_ICON:
            if (hasTarget && (targetCopy.kind == DockItemKind::PinnedApp || targetCopy.kind == DockItemKind::StartMenu)) {
                ResetItemIcon(targetCopy);
            }
            break;
        case IDM_ITEM_MOVE_LEFT:
            if (hasTarget && targetCopy.kind == DockItemKind::PinnedApp) {
                MovePinnedItem(targetCopy, -1);
            }
            break;
        case IDM_ITEM_MOVE_RIGHT:
            if (hasTarget && targetCopy.kind == DockItemKind::PinnedApp) {
                MovePinnedItem(targetCopy, +1);
            }
            break;
        case IDM_ITEM_REMOVE:
            if (hasTarget && targetCopy.kind == DockItemKind::PinnedApp) {
                RemovePinnedItem(targetCopy);
            }
            break;
        case IDM_ADD_APP:
            AddAppsViaDialog();
            break;
        case IDM_TRAY_POPUP: {
            POINT anchor = GetTrayButtonAnchorScreenPt();
            taskbar_.ToggleTrayPopup(anchor, config_.trayAutoRehideMs);
            if (taskbar_.IsPeeking()) {
                SetTimer(window_.Handle(), kTrayPeekTimerId, 150, nullptr);
            }
            StepAnimationAndRender(true);
            break;
        }
        case IDM_TRAY_PEEK:
            taskbar_.TriggerTrayPeek(config_.trayAutoRehideMs);
            if (taskbar_.IsPeeking()) {
                SetTimer(window_.Handle(), kTrayPeekTimerId, 150, nullptr);
            }
            StepAnimationAndRender(true);
            break;
        case IDM_OPEN_SETTINGS:
            OpenSettingsWindow();
            break;
        case IDM_TOGGLE_AUTOSTART:
            SetAutoStartEnabled(!IsAutoStartEnabled());
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_HIDE_TASKBAR:
            config_.hideSystemTaskbar = !config_.hideSystemTaskbar;
            taskbar_.SetHideTaskbarEnabled(config_.hideSystemTaskbar);
            configMgr_->Save(config_);
            RecalculateWindowGeometry(true, true);
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_AUTOHIDE_MAX:
            config_.autoHideOnMaximized = !config_.autoHideOnMaximized;
            configMgr_->Save(config_);
            UpdateAutoHideState();
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_HIDE_FULLSCREEN:
            config_.hideOnFullscreen = !config_.hideOnFullscreen;
            configMgr_->Save(config_);
            UpdateAutoHideState();
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_EDGE_SUMMON:
            config_.edgeSummonWhenHidden = !config_.edgeSummonWhenHidden;
            configMgr_->Save(config_);
            UpdateAutoHideState();
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_WINDOW_PREVIEW:
            config_.showWindowPreview = !config_.showWindowPreview;
            if (!config_.showWindowPreview) {
                previewPopup_.Hide();
                previewActiveIndex_ = -1;
            }
            configMgr_->Save(config_);
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_BACKGROUND:
            config_.showBackground = !config_.showBackground;
            configMgr_->Save(config_);
            StepAnimationAndRender(true);
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_REFLECTION:
            config_.showReflection = !config_.showReflection;
            configMgr_->Save(config_);
            RecalculateWindowGeometry(true, true);
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_TOGGLE_LOCK_ICONS:
            config_.lockIcons = !config_.lockIcons;
            configMgr_->Save(config_);
            settingsWindow_.RefreshFromConfig();
            break;
        case IDM_FLASH_COLOR_AMBER:
        case IDM_FLASH_COLOR_CYAN:
        case IDM_FLASH_COLOR_GREEN:
        case IDM_FLASH_COLOR_PINK:
        case IDM_FLASH_COLOR_PURPLE:
        case IDM_FLASH_COLOR_WHITE: {
            const char* hex = "#FFAD33";
            if (cmd == IDM_FLASH_COLOR_CYAN) hex = "#38BDF8";
            else if (cmd == IDM_FLASH_COLOR_GREEN) hex = "#22C55E";
            else if (cmd == IDM_FLASH_COLOR_PINK) hex = "#F472B6";
            else if (cmd == IDM_FLASH_COLOR_PURPLE) hex = "#A78BFA";
            else if (cmd == IDM_FLASH_COLOR_WHITE) hex = "#FFFFFF";
            config_.flashColor = hex;
            configMgr_->Save(config_);
            TriggerFlashPreview(itemIndex);
            settingsWindow_.RefreshFromConfig();
            break;
        }
        case IDM_FLASH_COLOR_CUSTOM:
            PickCustomFlashColor(itemIndex);
            break;
        case IDM_FLASH_PREVIEW:
            TriggerFlashPreview(itemIndex);
            break;
        case IDM_IMPORT_NEXUS:
            if (configMgr_->ImportFromNexusRegistry(config_)) {
                configMgr_->Save(config_);
                renderer_.GetIconCache().Clear();
                RebuildDisplayItems();
                RecalculateWindowGeometry(true);
            }
            break;
        case IDM_OPEN_CONFIG:
            ShellExecuteW(nullptr, L"open", configMgr_->GetConfigPath().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            break;
        case IDM_EXIT:
            PostQuitMessage(0);
            break;
        default:
            break;
    }
}

int DockController::FindPinnedIndex(const DockItem& snap) const {
    for (size_t i = 0; i < config_.pinnedItems.size(); ++i) {
        const auto& p = config_.pinnedItems[i];
        if (p.kind != snap.kind) continue;
        if (p.kind == DockItemKind::StartMenu) {
            return static_cast<int>(i);
        }
        if (p.kind == DockItemKind::PinnedApp) {
            if (!snap.targetPath.empty() && p.targetPath == snap.targetPath &&
                p.arguments == snap.arguments) {
                return static_cast<int>(i);
            }
            if (!snap.aumid.empty() && ToLower(p.aumid) == ToLower(snap.aumid)) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

bool DockController::AddPinnedFilePath(const std::wstring& wpath) {
    if (wpath.empty()) return false;
    std::wstring lower = NormalizePathLower(wpath);
    const wchar_t* fname = PathFindFileNameW(wpath.c_str());
    std::wstring label = fname ? fname : L"App";
    size_t dot = label.rfind(L'.');
    if (dot != std::wstring::npos && dot > 0) label.resize(dot);

    DockItem item;
    item.kind = DockItemKind::PinnedApp;
    item.label = label;
    item.targetPath = wpath;
    if (lower.size() > 4 && lower.substr(lower.size() - 4) == L".lnk") {
        ShortcutInfo info;
        if (ResolveShortcut(wpath, info)) {
            item.resolvedExePath = NormalizePathLower(info.targetPath);
            item.arguments = info.arguments;
            item.workingDir = info.workingDir;
        } else {
            item.resolvedExePath = lower;
        }
    } else {
        item.resolvedExePath = lower;
    }

    // Avoid duplicate pinned entries for the same target or resolved executable (while allowing distinct browser profile shortcuts)
    std::wstring newArgsLower = ToLower(item.arguments);
    for (const auto& existing : config_.pinnedItems) {
        if (existing.kind != DockItemKind::PinnedApp) continue;
        if (NormalizePathLower(existing.targetPath) == lower && ToLower(existing.arguments) == newArgsLower) {
            return false;
        }
        if (!item.resolvedExePath.empty() && !existing.resolvedExePath.empty() &&
            existing.resolvedExePath == item.resolvedExePath &&
            ToLower(existing.arguments) == newArgsLower) {
            return false;
        }
    }

    config_.pinnedItems.push_back(std::move(item));
    return true;
}

void DockController::AddAppsViaDialog() {
    std::vector<wchar_t> fileBuf(8192, L'\0');
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = L"应用程序与快捷方式 (*.exe;*.lnk)\0*.exe;*.lnk\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf.data();
    ofn.nMaxFile = static_cast<DWORD>(fileBuf.size());
    ofn.lpstrTitle = L"选择要添加到 LiteDock 的应用或快捷方式";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT |
                OFN_EXPLORER | OFN_NODEREFERENCELINKS | OFN_NOCHANGEDIR;

    if (!GetOpenFileNameW(&ofn)) return;

    bool added = false;
    const wchar_t* p = fileBuf.data();
    std::wstring first(p);
    p += first.size() + 1;

    if (*p == L'\0') {
        // Single file selected
        added = AddPinnedFilePath(first);
    } else {
        // Multiple files selected: first is directory, subsequent strings are filenames
        while (*p != L'\0') {
            std::wstring name(p);
            p += name.size() + 1;
            std::wstring full = first;
            if (!full.empty() && full.back() != L'\\' && full.back() != L'/') full += L'\\';
            full += name;
            if (AddPinnedFilePath(full)) added = true;
        }
    }

    if (added) {
        configMgr_->Save(config_);
        RebuildDisplayItems();
        RecalculateWindowGeometry(true, false);
    }
}

void DockController::PinRunningItem(const DockItem& snap) {
    if (snap.targetPath.empty() && snap.aumid.empty()) return;

    std::wstring targetLower = NormalizePathLower(snap.targetPath);
    std::wstring aumidLower = ToLower(snap.aumid);
    std::wstring argsLower = ToLower(snap.arguments);
    bool isProfileSpecific = argsLower.find(L"--profile-directory") != std::wstring::npos;

    for (const auto& existing : config_.pinnedItems) {
        if (existing.kind != DockItemKind::PinnedApp) continue;
        if (isProfileSpecific) {
            if (!aumidLower.empty() && ToLower(existing.aumid) == aumidLower) return;
            if (ToLower(existing.arguments) == argsLower) return;
            continue;
        }
        if (!aumidLower.empty() && ToLower(existing.aumid) == aumidLower) return;
        if (!targetLower.empty() &&
            (existing.resolvedExePath == targetLower || NormalizePathLower(existing.targetPath) == targetLower)) {
            return;
        }
    }

    DockItem pinned;
    pinned.kind = DockItemKind::PinnedApp;
    pinned.label = snap.label;
    pinned.targetPath = snap.targetPath;
    pinned.resolvedExePath = targetLower;
    pinned.aumid = snap.aumid;
    pinned.arguments = snap.arguments;
    pinned.customIconPath = snap.customIconPath;

    config_.pinnedItems.push_back(std::move(pinned));
    configMgr_->Save(config_);
    RebuildDisplayItems();
    RecalculateWindowGeometry(true, false);
}

void DockController::ChangeItemIconViaDialog(const DockItem& snap) {
    int idx = FindPinnedIndex(snap);
    if (idx < 0) return;

    wchar_t fileBuf[MAX_PATH * 4] = {};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = nullptr;
    ofn.lpstrFilter = L"图标与图片 (*.png;*.ico;*.bmp;*.jpg;*.jpeg)\0*.png;*.ico;*.bmp;*.jpg;*.jpeg\0程序与图标库 (*.exe;*.dll)\0*.exe;*.dll\0所有文件 (*.*)\0*.*\0";
    ofn.lpstrFile = fileBuf;
    ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuf));
    ofn.lpstrTitle = L"选择自定义图标";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;

    if (!GetOpenFileNameW(&ofn)) return;

    config_.pinnedItems[idx].customIconPath = fileBuf;
    configMgr_->Save(config_);
    renderer_.GetIconCache().Clear();
    RebuildDisplayItems();
    StepAnimationAndRender(true);
}

void DockController::ResetItemIcon(const DockItem& snap) {
    int idx = FindPinnedIndex(snap);
    if (idx < 0) return;
    if (config_.pinnedItems[idx].customIconPath.empty()) return;

    config_.pinnedItems[idx].customIconPath.clear();
    configMgr_->Save(config_);
    renderer_.GetIconCache().Clear();
    RebuildDisplayItems();
    StepAnimationAndRender(true);
}

void DockController::MovePinnedItem(const DockItem& snap, int delta) {
    int idx = FindPinnedIndex(snap);
    if (idx < 0) return;
    int targetIdx = idx + delta;
    if (targetIdx < 0 || targetIdx >= static_cast<int>(config_.pinnedItems.size())) return;

    std::swap(config_.pinnedItems[idx], config_.pinnedItems[targetIdx]);
    configMgr_->Save(config_);
    RebuildDisplayItems();
    StepAnimationAndRender(true);
}

void DockController::RemovePinnedItem(const DockItem& snap) {
    int idx = FindPinnedIndex(snap);
    if (idx < 0) return;

    config_.pinnedItems.erase(config_.pinnedItems.begin() + idx);
    configMgr_->Save(config_);
    RebuildDisplayItems();
    RecalculateWindowGeometry(true, false);
}

void DockController::HandleDropFiles(HDROP hDrop) {
    UINT count = DragQueryFileW(hDrop, 0xFFFFFFFF, nullptr, 0);
    bool added = false;
    for (UINT i = 0; i < count; ++i) {
        wchar_t path[MAX_PATH * 2] = {};
        if (DragQueryFileW(hDrop, i, path, MAX_PATH * 2) == 0) continue;
        if (AddPinnedFilePath(path)) {
            added = true;
        }
    }
    DragFinish(hDrop);

    if (added) {
        configMgr_->Save(config_);
        RebuildDisplayItems();
        RecalculateWindowGeometry(true, false);
    }
}

LRESULT DockController::HandleWindowMessage(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, bool& handled) {
    if (window_.ShellHookMessage() != 0 && msg == window_.ShellHookMessage()) {
        HandleShellHook(wParam, lParam);
        handled = true;
        return 0;
    }
    if (window_.TaskbarCreatedMessage() != 0 && msg == window_.TaskbarCreatedMessage()) {
        // Explorer restarted: re-hook shell notifications and re-hide the new taskbar if configured
        window_.ReRegisterShellHook();
        if (config_.hideSystemTaskbar) {
            taskbar_.SetHideTaskbarEnabled(true);
        }
        UpdateAutoHideState();
        RecalculateWindowGeometry(!autoHidden_ && !fullscreenSuppressed_, true);
        handled = true;
        return 0;
    }

    switch (msg) {
        case WM_NCHITTEST: {
            // Make empty transparent padding click-through so background windows remain clickable
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(hwnd, &pt);
            float xDip = static_cast<float>(pt.x) / monitor_.scale;
            float yDip = static_cast<float>(pt.y) / monitor_.scale;

            handled = true;
            if (!displayItems_.empty()) {
                float minX = displayItems_.front().drawX - 10.0f;
                float maxX = displayItems_.back().drawX + displayItems_.back().drawSize + 10.0f;
                float topY = baselineYDip_ - config_.magnifiedSize - 8.0f;
                float botY = winHeightDip_;
                if (xDip >= minX && xDip <= maxX && yDip >= topY && yDip <= botY) {
                    return HTCLIENT;
                }
            }
            return HTTRANSPARENT;
        }
        case WM_MOUSEACTIVATE:
            handled = true;
            return MA_NOACTIVATE;

        case WM_MOUSEMOVE: {
            float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / monitor_.scale;
            float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / monitor_.scale;
            mouseXDip_ = xDip;
            mouseYDip_ = yDip;

            if ((wParam & MK_LBUTTON) && dragCandidateIndex_ >= 0 && !config_.lockIcons) {
                if (!isDraggingPinned_ && std::abs(xDip - dragStartXDip_) >= 8.0f) {
                    isDraggingPinned_ = true;
                    SetCapture(hwnd);
                }
                if (isDraggingPinned_) {
                    UpdateDragReorder(xDip);
                    handled = true;
                    return 0;
                }
            }

            if (!mouseInside_) {
                mouseInside_ = true;
                if (!dismissSummonOnTimer_) {
                    KillTimer(hwnd, kSummonHideTimerId);
                }
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
            }
            StartAnimationLoop();
            // Throttle synchronous redraws on high-polling-rate mice (~120Hz cap) to prevent queue lag
            LARGE_INTEGER now = {};
            QueryPerformanceCounter(&now);
            double elapsedMs = (perfFreq_ > 0 && lastAnimQpc_ > 0)
                                   ? (static_cast<double>(now.QuadPart - lastAnimQpc_) * 1000.0 / static_cast<double>(perfFreq_))
                                   : 16.0;
            if (elapsedMs >= 8.0) {
                StepAnimationAndRender(true);
            }

            // Live DWM window preview scheduling when hovering over running apps
            if (config_.showWindowPreview && !taskbar_.IsPeeking()) {
                int hitIdx = AnimationEngine::HitTest(displayItems_, xDip, yDip);
                if (hitIdx != previewHoverIndex_) {
                    previewHoverIndex_ = hitIdx;
                    KillTimer(hwnd, kPreviewHoverTimerId);
                    KillTimer(hwnd, kPreviewHideTimerId);
                    if (hitIdx >= 0 && hitIdx < static_cast<int>(displayItems_.size()) &&
                        !displayItems_[hitIdx].windows.empty() && !displayItems_[hitIdx].isExiting) {
                        if (previewPopup_.IsVisible()) {
                            // Already open: switch smoothly to the newly hovered running app
                            ShowPreviewForItem(hitIdx);
                        } else {
                            SetTimer(hwnd, kPreviewHoverTimerId, 360, nullptr);
                        }
                    } else if (previewPopup_.IsVisible()) {
                        SetTimer(hwnd, kPreviewHideTimerId, 240, nullptr);
                    }
                }
            }
            handled = true;
            return 0;
        }
        case WM_MOUSELEAVE: {
            if (isDraggingPinned_) {
                handled = true;
                return 0;
            }
            mouseInside_ = false;
            mouseXDip_ = -1000.0f;
            mouseYDip_ = -1000.0f;
            hoveredIndex_ = -1;
            previewHoverIndex_ = -1;
            KillTimer(hwnd, kPreviewHoverTimerId);
            if (previewPopup_.IsVisible()) {
                SetTimer(hwnd, kPreviewHideTimerId, 240, nullptr);
            }
            StartAnimationLoop();
            if (temporarilySummoned_) {
                SetTimer(hwnd, kSummonHideTimerId, 380, nullptr);
            } else if (config_.autoHideOnMaximized || config_.hideOnFullscreen) {
                // If an app maximized while the cursor was still over the Dock, hide cleanly once cursor leaves
                UpdateAutoHideState();
            }
            handled = true;
            return 0;
        }
        case WM_LBUTTONDOWN: {
            float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / monitor_.scale;
            float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / monitor_.scale;
            int idx = AnimationEngine::HitTest(displayItems_, xDip, yDip);
            if (!config_.lockIcons && idx >= 0 && idx < static_cast<int>(config_.pinnedItems.size())) {
                dragCandidateIndex_ = idx;
                dragStartXDip_ = xDip;
                dragCurrentXDip_ = xDip;
                isDraggingPinned_ = false;
            } else {
                dragCandidateIndex_ = -1;
                isDraggingPinned_ = false;
            }
            handled = true;
            return 0;
        }
        case WM_LBUTTONUP: {
            if (isDraggingPinned_) {
                EndDragReorder(true);
                handled = true;
                return 0;
            }
            dragCandidateIndex_ = -1;
            float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / monitor_.scale;
            float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / monitor_.scale;
            int idx = AnimationEngine::HitTest(displayItems_, xDip, yDip);
            if (idx >= 0) {
                HandleLeftClick(idx);
            }
            handled = true;
            return 0;
        }
        case WM_CAPTURECHANGED: {
            if (isDraggingPinned_) {
                EndDragReorder(true);
            }
            handled = true;
            return 0;
        }
        case WM_RBUTTONUP: {
            if (isDraggingPinned_) {
                EndDragReorder(true);
            }
            dragCandidateIndex_ = -1;
            float xDip = static_cast<float>(GET_X_LPARAM(lParam)) / monitor_.scale;
            float yDip = static_cast<float>(GET_Y_LPARAM(lParam)) / monitor_.scale;
            int idx = AnimationEngine::HitTest(displayItems_, xDip, yDip);
            POINT screenPt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ClientToScreen(hwnd, &screenPt);
            HandleContextMenu(screenPt, idx);
            handled = true;
            return 0;
        }
        case WM_DROPFILES: {
            HandleDropFiles(reinterpret_cast<HDROP>(wParam));
            handled = true;
            return 0;
        }
        case WM_HOTKEY: {
            if (wParam == HotkeyManager::kHotkeyTrayPeek) {
                POINT anchor = GetTrayButtonAnchorScreenPt();
                taskbar_.ToggleTrayPopup(anchor, config_.trayAutoRehideMs);
                SetTimer(hwnd, kTrayPeekTimerId, 150, nullptr);
                StepAnimationAndRender(true);
            }
            handled = true;
            return 0;
        }
        case WM_TIMER: {
            if (wParam == kAnimTimerId) {
                StepAnimationAndRender(false);
                handled = true;
                return 0;
            }
            if (wParam == kWindowDebounceTimerId) {
                KillTimer(hwnd, kWindowDebounceTimerId);
                windowDebouncePending_ = false;
                taskbar_.EnforceHiddenIfEnabled();
                if (temporarilySummoned_ && (dismissSummonOnTimer_ ||
                    (!mouseInside_ && !previewPopup_.IsCursorInside() && !taskbar_.IsPeeking()))) {
                    temporarilySummoned_ = false;
                    dismissSummonOnTimer_ = false;
                }
                // Update display items first while hidden so UpdateAutoHideState() paints the latest frame before revealing!
                RebuildDisplayItems();
                UpdateAutoHideState();
                // Do not resize window on normal app open/close (pre-allocated transparent headroom prevents jitter)
                RecalculateWindowGeometry(!autoHidden_ && !fullscreenSuppressed_, false);
                handled = true;
                return 0;
            }
            if (wParam == kTrayPeekTimerId) {
                if (!taskbar_.UpdatePeekState()) {
                    KillTimer(hwnd, kTrayPeekTimerId);
                    StepAnimationAndRender(true);
                }
                handled = true;
                return 0;
            }
            if (wParam == kSummonHideTimerId) {
                KillTimer(hwnd, kSummonHideTimerId);
                bool forceDismiss = dismissSummonOnTimer_;
                dismissSummonOnTimer_ = false;
                if (forceDismiss || (!mouseInside_ && !taskbar_.IsPeeking() && !previewPopup_.IsCursorInside())) {
                    temporarilySummoned_ = false;
                    previewPopup_.Hide();
                    previewActiveIndex_ = -1;
                    UpdateAutoHideState();
                }
                handled = true;
                return 0;
            }
            if (wParam == kFlashPreviewTimerId) {
                KillTimer(hwnd, kFlashPreviewTimerId);
                flashPreviewIndex_ = -1;
                SyncFlashingFlags();
                StepAnimationAndRender(true);
                handled = true;
                return 0;
            }
            if (wParam == kFlashClearTimerId) {
                KillTimer(hwnd, kFlashClearTimerId);
                const ULONGLONG now = GetTickCount64();
                bool changed = false;
                ULONGLONG nextDeadline = 0;
                for (auto it = pendingFlashClear_.begin(); it != pendingFlashClear_.end(); ) {
                    if (now >= it->second) {
                        if (flashingWindows_.erase(it->first) > 0) {
                            changed = true;
                        }
                        it = pendingFlashClear_.erase(it);
                    } else {
                        if (nextDeadline == 0 || it->second < nextDeadline) {
                            nextDeadline = it->second;
                        }
                        ++it;
                    }
                }
                if (nextDeadline > now) {
                    SetTimer(hwnd, kFlashClearTimerId, static_cast<UINT>(nextDeadline - now + 20), nullptr);
                }
                if (changed) {
                    SyncFlashingFlags();
                    if (!autoHidden_ && !fullscreenSuppressed_) {
                        StepAnimationAndRender(true);
                    }
                }
                handled = true;
                return 0;
            }
            if (wParam == kPreviewHoverTimerId) {
                KillTimer(hwnd, kPreviewHoverTimerId);
                if (mouseInside_ && previewHoverIndex_ >= 0 && !isDraggingPinned_) {
                    ShowPreviewForItem(previewHoverIndex_);
                }
                handled = true;
                return 0;
            }
            if (wParam == kPreviewHideTimerId) {
                KillTimer(hwnd, kPreviewHideTimerId);
                if (!previewPopup_.IsCursorInside()) {
                    if (!mouseInside_ || previewHoverIndex_ != previewActiveIndex_) {
                        previewPopup_.Hide();
                        previewActiveIndex_ = -1;
                        if (temporarilySummoned_ && !mouseInside_) {
                            SetTimer(hwnd, kSummonHideTimerId, 260, nullptr);
                        }
                    }
                }
                handled = true;
                return 0;
            }
            break;
        }
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED: {
            UpdateAutoHideState();
            RecalculateWindowGeometry(!autoHidden_ && !fullscreenSuppressed_, true);
            handled = true;
            return 0;
        }
        case WM_QUERYENDSESSION:
        case WM_ENDSESSION:
            taskbar_.RestoreTaskbar();
            break;
        case WM_DESTROY:
            StopAnimationLoop();
            taskbar_.RestoreTaskbar();
            PostQuitMessage(0);
            handled = true;
            return 0;
        default:
            break;
    }
    return 0;
}

} // namespace litedock
