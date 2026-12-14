#include "ui/WindowPreviewPopup.h"

#include <windowsx.h>
#include <algorithm>
#include <cmath>

namespace litedock {

namespace {
constexpr wchar_t kPreviewClassName[] = L"LiteDockWindowPreviewClass";
constexpr DWORD kDwmwaUseImmersiveDarkMode = 20;
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwaBorderColor = 34;
constexpr DWORD kDwmwcpRound = 2;
} // namespace

WindowPreviewPopup::~WindowPreviewPopup() {
    Destroy();
}

bool WindowPreviewPopup::Initialize(
    HINSTANCE hInst,
    WindowActionCallback onSelectWindow,
    WindowActionCallback onCloseWindow,
    LeaveCallback onMouseLeave) {

    onSelectWindow_ = std::move(onSelectWindow);
    onCloseWindow_ = std::move(onCloseWindow);
    onMouseLeave_ = std::move(onMouseLeave);

    WNDCLASSEXW wc = {};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kPreviewClassName;
    RegisterClassExW(&wc);

    hwnd_ = CreateWindowExW(
        WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        kPreviewClassName,
        L"",
        WS_POPUP,
        0, 0, 200, 140,
        nullptr, nullptr, hInst, this);

    if (!hwnd_) return false;

    BOOL dark = TRUE;
    DwmSetWindowAttribute(hwnd_, kDwmwaUseImmersiveDarkMode, &dark, sizeof(dark));
    DWORD corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
    COLORREF borderColor = RGB(72, 76, 88);
    DwmSetWindowAttribute(hwnd_, kDwmwaBorderColor, &borderColor, sizeof(borderColor));

    return true;
}

void WindowPreviewPopup::UnregisterAllThumbnails() {
    for (auto& c : cards_) {
        if (c.thumb) {
            DwmUnregisterThumbnail(c.thumb);
            c.thumb = nullptr;
        }
    }
    cards_.clear();
    hoveredCard_ = -1;
    hoveredClose_ = false;
}

void WindowPreviewPopup::ShowForWindows(
    const std::vector<HWND>& windows,
    POINT anchorScreenPt,
    const RECT& monitorRect,
    float dpiScale) {

    if (!hwnd_) return;
    UnregisterAllThumbnails();

    std::vector<HWND> valid;
    for (HWND h : windows) {
        if (h && IsWindow(h) && IsWindowVisible(h)) {
            valid.push_back(h);
            if (valid.size() >= 6) break;
        }
    }
    if (valid.empty()) {
        Hide();
        return;
    }

    scale_ = (dpiScale > 0.5f) ? dpiScale : 1.0f;
    auto dip = [&](float v) { return static_cast<int>(std::round(v * scale_)); };

    if (titleFont_) {
        DeleteObject(titleFont_);
        titleFont_ = nullptr;
    }
    titleFont_ = CreateFontW(
        -dip(12.0f), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    const int padOuter = dip(10.0f);
    const int cardGap = dip(8.0f);
    const int cardW = dip(valid.size() > 4 ? 176.0f : 204.0f);
    const int headerH = dip(26.0f);
    const int thumbAreaH = dip(valid.size() > 4 ? 104.0f : 120.0f);
    const int cardPad = dip(6.0f);
    const int cardH = headerH + thumbAreaH + cardPad;
    const int closeBtnSize = dip(20.0f);

    const int totalW = padOuter * 2 + static_cast<int>(valid.size()) * cardW +
                       static_cast<int>(valid.size() - 1) * cardGap;
    const int totalH = padOuter * 2 + cardH;

    int x = anchorScreenPt.x - totalW / 2;
    int y = anchorScreenPt.y - totalH - dip(10.0f);
    int margin = dip(12.0f);
    x = std::clamp(x, static_cast<int>(monitorRect.left + margin),
                   std::max(static_cast<int>(monitorRect.left + margin), static_cast<int>(monitorRect.right) - totalW - margin));
    y = std::clamp(y, static_cast<int>(monitorRect.top + margin),
                   std::max(static_cast<int>(monitorRect.top + margin), static_cast<int>(monitorRect.bottom) - totalH - margin));

    SetWindowPos(hwnd_, HWND_TOPMOST, x, y, totalW, totalH, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    visible_ = true;

    for (size_t i = 0; i < valid.size(); ++i) {
        Card card;
        card.targetHwnd = valid[i];

        wchar_t buf[128] = {};
        if (GetWindowTextW(card.targetHwnd, buf, 128) > 0) {
            card.title = buf;
        } else {
            card.title = L"窗口";
        }

        int cx = padOuter + static_cast<int>(i) * (cardW + cardGap);
        int cy = padOuter;
        card.cardRect = {cx, cy, cx + cardW, cy + cardH};
        card.closeRect = {
            cx + cardW - closeBtnSize - dip(3.0f),
            cy + (headerH - closeBtnSize) / 2,
            cx + cardW - dip(3.0f),
            cy + (headerH + closeBtnSize) / 2
        };

        RECT availThumb = {
            cx + cardPad,
            cy + headerH,
            cx + cardW - cardPad,
            cy + headerH + thumbAreaH
        };
        card.thumbRect = availThumb;

        HTHUMBNAIL thumb = nullptr;
        if (SUCCEEDED(DwmRegisterThumbnail(hwnd_, card.targetHwnd, &thumb)) && thumb) {
            card.thumb = thumb;

            SIZE srcSz = {};
            RECT dst = availThumb;
            if (SUCCEEDED(DwmQueryThumbnailSourceSize(thumb, &srcSz)) && srcSz.cx > 0 && srcSz.cy > 0) {
                float availW = static_cast<float>(availThumb.right - availThumb.left);
                float availH = static_cast<float>(availThumb.bottom - availThumb.top);
                float ratio = std::min(availW / static_cast<float>(srcSz.cx), availH / static_cast<float>(srcSz.cy));
                int drawW = std::max(1, static_cast<int>(std::round(srcSz.cx * ratio)));
                int drawH = std::max(1, static_cast<int>(std::round(srcSz.cy * ratio)));
                int dx = availThumb.left + (static_cast<int>(availW) - drawW) / 2;
                int dy = availThumb.top + (static_cast<int>(availH) - drawH) / 2;
                dst = {dx, dy, dx + drawW, dy + drawH};
            }
            card.thumbRect = dst;

            DWM_THUMBNAIL_PROPERTIES props = {};
            props.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
            props.rcDestination = dst;
            props.fVisible = TRUE;
            props.opacity = 255;
            props.fSourceClientAreaOnly = FALSE;
            DwmUpdateThumbnailProperties(thumb, &props);
        }

        cards_.push_back(std::move(card));
    }

    InvalidateRect(hwnd_, nullptr, FALSE);
}

void WindowPreviewPopup::Hide() {
    UnregisterAllThumbnails();
    trackingLeave_ = false;
    visible_ = false;
    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void WindowPreviewPopup::Destroy() {
    Hide();
    if (titleFont_) {
        DeleteObject(titleFont_);
        titleFont_ = nullptr;
    }
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool WindowPreviewPopup::IsCursorInside() const {
    if (!hwnd_ || !visible_) return false;
    POINT pt = {};
    RECT rc = {};
    if (!GetCursorPos(&pt) || !GetWindowRect(hwnd_, &rc)) return false;
    // Small 8px downward tolerance bridges the gap between Dock icons and the popup
    rc.bottom += static_cast<LONG>(std::round(14.0f * scale_));
    return PtInRect(&rc, pt) != FALSE;
}

void WindowPreviewPopup::UpdateHover(POINT clientPt) {
    int newCard = -1;
    bool newClose = false;
    for (size_t i = 0; i < cards_.size(); ++i) {
        if (PtInRect(&cards_[i].cardRect, clientPt)) {
            newCard = static_cast<int>(i);
            newClose = PtInRect(&cards_[i].closeRect, clientPt) != FALSE;
            break;
        }
    }
    if (newCard != hoveredCard_ || newClose != hoveredClose_) {
        hoveredCard_ = newCard;
        hoveredClose_ = newClose;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }
}

void WindowPreviewPopup::Paint() {
    PAINTSTRUCT ps = {};
    HDC hdc = BeginPaint(hwnd_, &ps);
    RECT rc = {};
    GetClientRect(hwnd_, &rc);
    int w = std::max(1, static_cast<int>(rc.right - rc.left));
    int h = std::max(1, static_cast<int>(rc.bottom - rc.top));

    HDC mem = CreateCompatibleDC(hdc);
    HBITMAP bmp = CreateCompatibleBitmap(hdc, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);

    // Win11 dark translucent-tone slate surface
    HBRUSH bg = CreateSolidBrush(RGB(30, 32, 38));
    FillRect(mem, &rc, bg);
    DeleteObject(bg);

    HGDIOBJ oldFont = titleFont_ ? SelectObject(mem, titleFont_) : nullptr;
    SetBkMode(mem, TRANSPARENT);

    int radius = static_cast<int>(std::round(8.0f * scale_));

    for (size_t i = 0; i < cards_.size(); ++i) {
        const auto& c = cards_[i];
        bool isHov = (static_cast<int>(i) == hoveredCard_);

        HBRUSH cardBrush = CreateSolidBrush(isHov ? RGB(48, 52, 62) : RGB(38, 41, 49));
        HPEN cardPen = CreatePen(PS_SOLID, 1, isHov ? RGB(96, 154, 246) : RGB(56, 60, 72));
        HGDIOBJ ob = SelectObject(mem, cardBrush);
        HGDIOBJ op = SelectObject(mem, cardPen);
        RoundRect(mem, c.cardRect.left, c.cardRect.top, c.cardRect.right, c.cardRect.bottom, radius, radius);
        SelectObject(mem, ob);
        SelectObject(mem, op);
        DeleteObject(cardBrush);
        DeleteObject(cardPen);

        // Title text (clipped before close button)
        RECT textRc = {
            c.cardRect.left + static_cast<int>(std::round(8.0f * scale_)),
            c.cardRect.top + static_cast<int>(std::round(3.0f * scale_)),
            c.closeRect.left - static_cast<int>(std::round(4.0f * scale_)),
            c.closeRect.bottom + static_cast<int>(std::round(2.0f * scale_))
        };
        SetTextColor(mem, isHov ? RGB(248, 250, 252) : RGB(212, 218, 228));
        DrawTextW(mem, c.title.c_str(), -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

        // Close button ("×")
        if (isHov) {
            if (hoveredClose_) {
                HBRUSH redBrush = CreateSolidBrush(RGB(210, 48, 56));
                HPEN nullPen = static_cast<HPEN>(GetStockObject(NULL_PEN));
                HGDIOBJ ob2 = SelectObject(mem, redBrush);
                HGDIOBJ op2 = SelectObject(mem, nullPen);
                int cr = static_cast<int>(std::round(5.0f * scale_));
                RoundRect(mem, c.closeRect.left, c.closeRect.top, c.closeRect.right + 1, c.closeRect.bottom + 1, cr, cr);
                SelectObject(mem, ob2);
                SelectObject(mem, op2);
                DeleteObject(redBrush);
            }
            SetTextColor(mem, hoveredClose_ ? RGB(255, 255, 255) : RGB(195, 202, 214));
            RECT xRc = c.closeRect;
            DrawTextW(mem, L"×", -1, &xRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        }
    }

    if (oldFont) SelectObject(mem, oldFont);

    BitBlt(hdc, 0, 0, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd_, &ps);
}

LRESULT CALLBACK WindowPreviewPopup::WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        auto* self = reinterpret_cast<WindowPreviewPopup*>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        return TRUE;
    }
    auto* self = reinterpret_cast<WindowPreviewPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) return self->HandleMessage(msg, wParam, lParam);
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

LRESULT WindowPreviewPopup::HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            Paint();
            return 0;
        case WM_MOUSEMOVE: {
            if (!trackingLeave_) {
                trackingLeave_ = true;
                TRACKMOUSEEVENT tme = {};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd_;
                TrackMouseEvent(&tme);
            }
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            UpdateHover(pt);
            return 0;
        }
        case WM_MOUSELEAVE: {
            trackingLeave_ = false;
            hoveredCard_ = -1;
            hoveredClose_ = false;
            InvalidateRect(hwnd_, nullptr, FALSE);
            if (onMouseLeave_) onMouseLeave_();
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT pt = {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            UpdateHover(pt);
            if (hoveredCard_ >= 0 && hoveredCard_ < static_cast<int>(cards_.size())) {
                HWND target = cards_[hoveredCard_].targetHwnd;
                bool isClose = hoveredClose_;
                Hide();
                if (isClose) {
                    if (onCloseWindow_) onCloseWindow_(target);
                } else {
                    if (onSelectWindow_) onSelectWindow_(target);
                }
            }
            return 0;
        }
        default:
            return DefWindowProcW(hwnd_, msg, wParam, lParam);
    }
}

} // namespace litedock
