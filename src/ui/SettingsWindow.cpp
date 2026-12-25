#include "ui/SettingsWindow.h"
#include "utils/Win32Helpers.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <string>

namespace litedock {

namespace {
constexpr wchar_t kSettingsClassName[] = L"LiteDockSettingsWindowClass";
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwcpRound = 2;
constexpr COLORREF kDarkBg = RGB(30, 33, 40);
constexpr COLORREF kTextPrimary = RGB(232, 236, 244);
constexpr COLORREF kTextAccent = RGB(125, 200, 255);
} // namespace

SettingsWindow::~SettingsWindow() {
    Close();
}

void SettingsWindow::Show(HINSTANCE hInst, DockConfig* config, Callbacks callbacks) {
    hInst_ = hInst;
    config_ = config;
    callbacks_ = std::move(callbacks);

    if (IsOpen()) {
        SyncControlsFromConfig();
        ShowWindow(hwnd_, SW_RESTORE);
        SetForegroundWindow(hwnd_);
        return;
    }

    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst_;
    wc.hIcon = LoadIconW(hInst_, MAKEINTRESOURCEW(101));
    wc.hIconSm = LoadIconW(hInst_, MAKEINTRESOURCEW(101));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kSettingsClassName;
    RegisterClassExW(&wc);

    MonitorInfoData mon = MonitorManager::GetTargetMonitor(config_ ? config_->monitorIndex : -1);
    scale_ = (mon.scale > 0.5f) ? mon.scale : 1.0f;
    auto dip = [&](float v) { return static_cast<int>(std::round(v * scale_)); };

    int winW = dip(470.0f);
    int winH = dip(628.0f);
    int monW = mon.workRect.right - mon.workRect.left;
    int monH = mon.workRect.bottom - mon.workRect.top;
    int x = mon.workRect.left + (monW - winW) / 2;
    int y = mon.workRect.top + (monH - winH) / 2;

    bgBrush_ = CreateSolidBrush(kDarkBg);
    fontNormal_ = CreateFontW(
        -dip(13.0f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");
    fontBold_ = CreateFontW(
        -dip(14.0f), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    hwnd_ = CreateWindowExW(
        WS_EX_APPWINDOW,
        kSettingsClassName,
        L"LiteDock 偏好设置",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        x, y, winW, winH,
        nullptr, nullptr, hInst_, this);

    if (!hwnd_) return;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark));
    DWORD corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));

    CreateControls();
    SyncControlsFromConfig();

    ShowWindow(hwnd_, SW_SHOW);
    SetForegroundWindow(hwnd_);
}

void SettingsWindow::RefreshFromConfig() {
    if (IsOpen()) {
        SyncControlsFromConfig();
    }
}

void SettingsWindow::Close() {
    if (hwnd_ && IsWindow(hwnd_)) {
        DestroyWindow(hwnd_);
    }
    hwnd_ = nullptr;
    if (fontNormal_) { DeleteObject(fontNormal_); fontNormal_ = nullptr; }
    if (fontBold_) { DeleteObject(fontBold_); fontBold_ = nullptr; }
    if (bgBrush_) { DeleteObject(bgBrush_); bgBrush_ = nullptr; }
}

void SettingsWindow::CreateControls() {
    auto dip = [&](float v) { return static_cast<int>(std::round(v * scale_)); };
    auto setFont = [&](HWND h, bool bold = false) {
        SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(bold ? fontBold_ : fontNormal_), TRUE);
    };

    const int marginX = dip(20.0f);
    const int labelW = dip(112.0f);
    const int sliderX = marginX + labelW;
    const int sliderW = dip(230.0f);
    const int valX = sliderX + sliderW + dip(8.0f);
    const int valW = dip(64.0f);
    const int rowH = dip(28.0f);

    int y = dip(14.0f);

    // Section 1: Appearance
    HWND sec1 = CreateWindowExW(0, L"STATIC", L"外观与动效（拖动实时生效）",
                                WS_CHILD | WS_VISIBLE, marginX, y, dip(360.0f), dip(22.0f),
                                hwnd_, nullptr, hInst_, nullptr);
    setFont(sec1, true);
    y += dip(26.0f);

    auto addSliderRow = [&](const wchar_t* title, int sliderId, int valId, int minV, int maxV) {
        HWND lbl = CreateWindowExW(0, L"STATIC", title, WS_CHILD | WS_VISIBLE,
                                   marginX, y + dip(4.0f), labelW, dip(20.0f),
                                   hwnd_, nullptr, hInst_, nullptr);
        setFont(lbl);

        HWND sld = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                                   WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                                   sliderX, y, sliderW, dip(24.0f),
                                   hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(sliderId)), hInst_, nullptr);
        SendMessageW(sld, TBM_SETRANGE, TRUE, MAKELONG(minV, maxV));

        HWND val = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_RIGHT,
                                   valX, y + dip(4.0f), valW, dip(20.0f),
                                   hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(valId)), hInst_, nullptr);
        setFont(val);
        y += rowH;
    };

    addSliderRow(L"基础图标尺寸", IDC_SLIDER_ICON_SIZE, IDC_VAL_ICON_SIZE, 24, 56);
    addSliderRow(L"悬停放大尺寸", IDC_SLIDER_MAG_SIZE, IDC_VAL_MAG_SIZE, 28, 72);
    addSliderRow(L"图标水平间距", IDC_SLIDER_SPACING, IDC_VAL_SPACING, 4, 32);
    addSliderRow(L"镜面倒影比例", IDC_SLIDER_REFLECTION, IDC_VAL_REFLECTION, 0, 100);
    addSliderRow(L"底部垂直偏移", IDC_SLIDER_BOTTOM_OFFSET, IDC_VAL_BOTTOM_OFFSET, -20, 40);
    addSliderRow(L"水平居中偏移", IDC_SLIDER_X_OFFSET, IDC_VAL_X_OFFSET, -40, 40);

    y += dip(4.0f);
    HWND chkRefl = CreateWindowExW(0, L"BUTTON", L"显示图标镜面倒影",
                                   WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                   marginX, y, dip(190.0f), dip(22.0f),
                                   hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CHK_REFLECTION)), hInst_, nullptr);
    setFont(chkRefl);

    HWND chkBg = CreateWindowExW(0, L"BUTTON", L"显示半透明背景底板",
                                 WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                 marginX + dip(205.0f), y, dip(200.0f), dip(22.0f),
                                 hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CHK_BACKGROUND)), hInst_, nullptr);
    setFont(chkBg);
    y += dip(30.0f);

    // Flash color controls
    HWND btnColor = CreateWindowExW(0, L"BUTTON", L"选择消息闪动颜色...",
                                    WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                    marginX, y, dip(150.0f), dip(26.0f),
                                    hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_FLASH_COLOR)), hInst_, nullptr);
    setFont(btnColor);

    HWND btnPrev = CreateWindowExW(0, L"BUTTON", L"预览闪动 (3秒)",
                                   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   marginX + dip(160.0f), y, dip(120.0f), dip(26.0f),
                                   hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_FLASH_PREVIEW)), hInst_, nullptr);
    setFont(btnPrev);

    HWND lblHex = CreateWindowExW(0, L"STATIC", L"#FFAD33",
                                  WS_CHILD | WS_VISIBLE,
                                  marginX + dip(292.0f), y + dip(4.0f), dip(100.0f), dip(20.0f),
                                  hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LBL_FLASH_HEX)), hInst_, nullptr);
    setFont(lblHex);
    y += dip(40.0f);

    // Section 2: Behavior & System
    HWND sec2 = CreateWindowExW(0, L"STATIC", L"行为与系统集成",
                                WS_CHILD | WS_VISIBLE, marginX, y, dip(360.0f), dip(22.0f),
                                hwnd_, nullptr, hInst_, nullptr);
    setFont(sec2, true);
    y += dip(26.0f);

    // Monitor dropdown
    HWND lblMon = CreateWindowExW(0, L"STATIC", L"显示所在屏幕",
                                  WS_CHILD | WS_VISIBLE, marginX, y + dip(4.0f), labelW, dip(20.0f),
                                  hwnd_, nullptr, hInst_, nullptr);
    setFont(lblMon);

    HWND cmbMon = CreateWindowExW(0, L"COMBOBOX", L"",
                                  WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                                  sliderX, y, dip(290.0f), dip(160.0f),
                                  hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_COMBO_MONITOR)), hInst_, nullptr);
    setFont(cmbMon);

    monitors_ = MonitorManager::EnumerateMonitors();
    SendMessageW(cmbMon, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"自动跟随主显示器"));
    for (const auto& m : monitors_) {
        SendMessageW(cmbMon, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(m.displayName.c_str()));
    }
    y += dip(34.0f);

    auto addCheckPair = [&](const wchar_t* text1, int id1, const wchar_t* text2, int id2) {
        HWND c1 = CreateWindowExW(0, L"BUTTON", text1, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                  marginX, y, dip(198.0f), dip(22.0f),
                                  hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id1)), hInst_, nullptr);
        setFont(c1);
        if (text2) {
            HWND c2 = CreateWindowExW(0, L"BUTTON", text2, WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      marginX + dip(205.0f), y, dip(210.0f), dip(22.0f),
                                      hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id2)), hInst_, nullptr);
            setFont(c2);
        }
        y += dip(28.0f);
    };

    addCheckPair(L"开机自启 (管理员免 UAC)", IDC_CHK_AUTOSTART, L"隐藏 Windows 系统任务栏", IDC_CHK_HIDE_TASKBAR);
    addCheckPair(L"最大化窗口时自动隐藏", IDC_CHK_AUTOHIDE_MAX, L"全屏/游戏时完全隐藏", IDC_CHK_HIDE_FULLSCREEN);
    addCheckPair(L"隐藏时底部边缘唤出", IDC_CHK_EDGE_SUMMON, L"Win+D 显示桌面保持可见", IDC_CHK_WIN_D);
    addCheckPair(L"悬停多窗口实时预览", IDC_CHK_PREVIEW, L"锁定图标位置 (防误拖排序)", IDC_CHK_LOCK_ICONS);

    y += dip(16.0f);
    HWND btnJson = CreateWindowExW(0, L"BUTTON", L"打开 config.json",
                                   WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                   marginX, y, dip(140.0f), dip(28.0f),
                                   hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_OPEN_JSON)), hInst_, nullptr);
    setFont(btnJson);

    HWND btnClose = CreateWindowExW(0, L"BUTTON", L"完成并关闭",
                                    WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                    marginX + dip(295.0f), y, dip(115.0f), dip(28.0f),
                                    hwnd_, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BTN_CLOSE)), hInst_, nullptr);
    setFont(btnClose);
}

void SettingsWindow::UpdateSliderLabels() {
    if (!hwnd_ || !config_) return;
    SetDlgItemTextW(hwnd_, IDC_VAL_ICON_SIZE, (std::to_wstring(static_cast<int>(std::round(config_->iconSize))) + L" px").c_str());
    SetDlgItemTextW(hwnd_, IDC_VAL_MAG_SIZE, (std::to_wstring(static_cast<int>(std::round(config_->magnifiedSize))) + L" px").c_str());
    SetDlgItemTextW(hwnd_, IDC_VAL_SPACING, (std::to_wstring(static_cast<int>(std::round(config_->iconSpacing))) + L" px").c_str());
    SetDlgItemTextW(hwnd_, IDC_VAL_REFLECTION, (std::to_wstring(static_cast<int>(std::round(config_->reflectionRatio * 100.0f))) + L"%").c_str());
    SetDlgItemTextW(hwnd_, IDC_VAL_BOTTOM_OFFSET, (std::to_wstring(config_->bottomEdgeOffset) + L" px").c_str());
    SetDlgItemTextW(hwnd_, IDC_VAL_X_OFFSET, (std::to_wstring(static_cast<int>(std::round(config_->xOffsetPercent))) + L"%").c_str());
    SetDlgItemTextW(hwnd_, IDC_LBL_FLASH_HEX, Utf8ToWide(config_->flashColor).c_str());
}

void SettingsWindow::SyncControlsFromConfig() {
    if (!hwnd_ || !config_) return;
    syncing_ = true;

    SendDlgItemMessageW(hwnd_, IDC_SLIDER_ICON_SIZE, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::round(config_->iconSize)));
    SendDlgItemMessageW(hwnd_, IDC_SLIDER_MAG_SIZE, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::round(config_->magnifiedSize)));
    SendDlgItemMessageW(hwnd_, IDC_SLIDER_SPACING, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::round(config_->iconSpacing)));
    SendDlgItemMessageW(hwnd_, IDC_SLIDER_REFLECTION, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::round(config_->reflectionRatio * 100.0f)));
    SendDlgItemMessageW(hwnd_, IDC_SLIDER_BOTTOM_OFFSET, TBM_SETPOS, TRUE, static_cast<LPARAM>(config_->bottomEdgeOffset));
    SendDlgItemMessageW(hwnd_, IDC_SLIDER_X_OFFSET, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::round(config_->xOffsetPercent)));

    CheckDlgButton(hwnd_, IDC_CHK_REFLECTION, config_->showReflection ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_BACKGROUND, config_->showBackground ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_AUTOSTART, IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_HIDE_TASKBAR, config_->hideSystemTaskbar ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_AUTOHIDE_MAX, config_->autoHideOnMaximized ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_HIDE_FULLSCREEN, config_->hideOnFullscreen ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_EDGE_SUMMON, config_->edgeSummonWhenHidden ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_WIN_D, config_->keepVisibleOnShowDesktop ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_PREVIEW, config_->showWindowPreview ? BST_CHECKED : BST_UNCHECKED);
    CheckDlgButton(hwnd_, IDC_CHK_LOCK_ICONS, config_->lockIcons ? BST_CHECKED : BST_UNCHECKED);

    int selIdx = (config_->monitorIndex < 0 || config_->monitorIndex >= static_cast<int>(monitors_.size()))
                     ? 0
                     : (config_->monitorIndex + 1);
    SendDlgItemMessageW(hwnd_, IDC_COMBO_MONITOR, CB_SETCURSEL, static_cast<WPARAM>(selIdx), 0);

    UpdateSliderLabels();
    syncing_ = false;
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = reinterpret_cast<SettingsWindow*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_ERASEBKGND: {
            RECT rc = {};
            GetClientRect(hwnd_, &rc);
            FillRect(reinterpret_cast<HDC>(wParam), &rc, bgBrush_);
            return 1;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = reinterpret_cast<HDC>(wParam);
            HWND ctrl = reinterpret_cast<HWND>(lParam);
            int id = GetDlgCtrlID(ctrl);
            bool isValueLbl = (id >= IDC_VAL_ICON_SIZE && id <= IDC_VAL_X_OFFSET) || id == IDC_LBL_FLASH_HEX;
            SetTextColor(hdc, isValueLbl ? kTextAccent : kTextPrimary);
            SetBkColor(hdc, kDarkBg);
            return reinterpret_cast<LRESULT>(bgBrush_);
        }
        case WM_HSCROLL: {
            if (syncing_ || !config_) return 0;
            HWND sld = reinterpret_cast<HWND>(lParam);
            int id = GetDlgCtrlID(sld);
            int pos = static_cast<int>(SendMessageW(sld, TBM_GETPOS, 0, 0));

            bool needGeo = false;
            switch (id) {
                case IDC_SLIDER_ICON_SIZE:
                    config_->iconSize = static_cast<float>(pos);
                    if (config_->magnifiedSize < config_->iconSize) {
                        config_->magnifiedSize = config_->iconSize;
                        syncing_ = true;
                        SendDlgItemMessageW(hwnd_, IDC_SLIDER_MAG_SIZE, TBM_SETPOS, TRUE, pos);
                        syncing_ = false;
                    }
                    needGeo = true;
                    break;
                case IDC_SLIDER_MAG_SIZE:
                    config_->magnifiedSize = std::max(config_->iconSize, static_cast<float>(pos));
                    needGeo = true;
                    break;
                case IDC_SLIDER_SPACING:
                    config_->iconSpacing = static_cast<float>(pos);
                    needGeo = true;
                    break;
                case IDC_SLIDER_REFLECTION:
                    config_->reflectionRatio = static_cast<float>(pos) / 100.0f;
                    needGeo = true;
                    break;
                case IDC_SLIDER_BOTTOM_OFFSET:
                    config_->bottomEdgeOffset = pos;
                    needGeo = true;
                    break;
                case IDC_SLIDER_X_OFFSET:
                    config_->xOffsetPercent = static_cast<float>(pos);
                    needGeo = true;
                    break;
                default:
                    break;
            }
            UpdateSliderLabels();
            if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(needGeo);
            return 0;
        }
        case WM_COMMAND: {
            if (syncing_ || !config_) return 0;
            int id = LOWORD(wParam);
            int notify = HIWORD(wParam);

            switch (id) {
                case IDC_CHK_REFLECTION:
                    config_->showReflection = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(true);
                    break;
                case IDC_CHK_BACKGROUND:
                    config_->showBackground = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_CHK_AUTOSTART: {
                    bool en = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    SetAutoStartEnabled(en);
                    syncing_ = true;
                    CheckDlgButton(hwnd_, IDC_CHK_AUTOSTART, IsAutoStartEnabled() ? BST_CHECKED : BST_UNCHECKED);
                    syncing_ = false;
                    break;
                }
                case IDC_CHK_HIDE_TASKBAR: {
                    bool en = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onTaskbarHideToggled) callbacks_.onTaskbarHideToggled(en);
                    break;
                }
                case IDC_CHK_AUTOHIDE_MAX:
                    config_->autoHideOnMaximized = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_CHK_HIDE_FULLSCREEN:
                    config_->hideOnFullscreen = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_CHK_EDGE_SUMMON:
                    config_->edgeSummonWhenHidden = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_CHK_WIN_D:
                    config_->keepVisibleOnShowDesktop = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_CHK_PREVIEW:
                    config_->showWindowPreview = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_CHK_LOCK_ICONS:
                    config_->lockIcons = (IsDlgButtonChecked(hwnd_, id) == BST_CHECKED);
                    if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(false);
                    break;
                case IDC_COMBO_MONITOR:
                    if (notify == CBN_SELCHANGE) {
                        int sel = static_cast<int>(SendDlgItemMessageW(hwnd_, id, CB_GETCURSEL, 0, 0));
                        config_->monitorIndex = (sel <= 0) ? -1 : (sel - 1);
                        if (callbacks_.onConfigChanged) callbacks_.onConfigChanged(true);
                    }
                    break;
                case IDC_BTN_FLASH_COLOR:
                    if (callbacks_.onPickFlashColor) callbacks_.onPickFlashColor();
                    UpdateSliderLabels();
                    break;
                case IDC_BTN_FLASH_PREVIEW:
                    if (callbacks_.onPreviewFlash) callbacks_.onPreviewFlash();
                    break;
                case IDC_BTN_OPEN_JSON:
                    if (callbacks_.onOpenConfigFile) callbacks_.onOpenConfigFile();
                    break;
                case IDC_BTN_CLOSE:
                    PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                    break;
                default:
                    break;
            }
            return 0;
        }
        case WM_CLOSE:
            Close();
            return 0;
        case WM_NCDESTROY:
            hwnd_ = nullptr;
            return 0;
        default:
            return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}

} // namespace litedock
