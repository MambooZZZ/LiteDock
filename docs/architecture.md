# LiteDock Architecture (Phase 1–3 Complete)

Lightweight Windows 11 desktop Dock built with **C++20 + Win32 + Direct2D (WIC RenderTarget) + `UpdateLayeredWindow` + DWM Thumbnail API**.

## Performance Profile (Verified on Win11)
- **Single EXE size**: ~233 KB (zero external runtime dependencies)
- **Private Memory**: ~15–17 MB
- **Idle CPU**: 0.0% (strictly event-driven `GetMessage` + `SetWinEventHook` + `SHELLHOOK`; animation timers stop automatically upon settling)

## Core Features
1. **Visuals & Animations** (`DockRenderer`, `AnimationEngine`):
   - Minimalist transparent bar (optional frosted dark pill background) + 60% gradient mirror reflection.
   - Snappy narrow-wave hover magnification, click bounce, smooth jitter-free enter/exit animations for dynamic running apps, and customizable `HSHELL_FLASH` breathing glow alerts (6 presets + native color picker + 3s preview).
2. **Hidden Taskbar + Direct Native Tray Popup** (`TaskbarController`):
   - Click the right-end `^` button or press `Alt + T` to open the Win11 native overflow tray popup (`TopLevelWindowForOverflowXamlIsland`) directly above the button without showing the taskbar.
   - Zero-flash relocation via pre-cloaking, UIA `InvokePattern` trigger (suppressing keyboard focus box/tooltips), secondary monitor taskbar cloaking, event-driven notification hide guard, and crash/exit restoration safety net.
3. **Window Tracking & Live DWM Preview** (`WindowTracker`, `WindowPreviewPopup`):
   - Stable first-seen ordering for unpinned running apps; automatic UWP/Packaged AUMID icon extraction (`shell:AppsFolder\<AUMID>`) including minimized windows; WeChat 4.x / QQ auxiliary window splitting (e.g., image preview gets its own icon).
   - Hover any running app icon to display hardware-accelerated live DWM thumbnails with click-to-switch and `×` close button.
   - `Win + D` Show Desktop visibility guard and in-Dock drag-and-drop reordering when unlocked.
4. **Long-Term Daily Use** (`SettingsWindow`, `MonitorManager`, `Win32Helpers`):
   - On-demand Win11 dark Settings dialog (0 bytes RAM when closed) with live slider preview for sizes, spacing, reflection, offsets, flash color, behavior toggles, and display selector.
   - One-click Windows auto-start (`HKCU\Software\Microsoft\Windows\CurrentVersion\Run\LiteDock`).

## Default Hotkeys
- `Alt + T`: Toggle native Win11 system tray content popup directly above Dock.
