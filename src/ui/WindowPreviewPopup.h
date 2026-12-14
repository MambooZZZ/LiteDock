#pragma once

#include <windows.h>
#include <dwmapi.h>
#include <functional>
#include <string>
#include <vector>

namespace litedock {

class WindowPreviewPopup {
public:
    using WindowActionCallback = std::function<void(HWND)>;
    using LeaveCallback = std::function<void()>;

    WindowPreviewPopup() = default;
    ~WindowPreviewPopup();

    bool Initialize(
        HINSTANCE hInst,
        WindowActionCallback onSelectWindow,
        WindowActionCallback onCloseWindow,
        LeaveCallback onMouseLeave);

    void ShowForWindows(
        const std::vector<HWND>& windows,
        POINT anchorScreenPt,
        const RECT& monitorRect,
        float dpiScale);

    void Hide();
    void Destroy();

    bool IsVisible() const { return visible_; }
    bool IsCursorInside() const;
    HWND Handle() const { return hwnd_; }

private:
    struct Card {
        HWND targetHwnd = nullptr;
        HTHUMBNAIL thumb = nullptr;
        std::wstring title;
        RECT cardRect = {};
        RECT thumbRect = {};
        RECT closeRect = {};
    };

    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);
    LRESULT HandleMessage(UINT msg, WPARAM wParam, LPARAM lParam);
    void UnregisterAllThumbnails();
    void Paint();
    void UpdateHover(POINT clientPt);

    HWND hwnd_ = nullptr;
    HFONT titleFont_ = nullptr;
    bool visible_ = false;
    bool trackingLeave_ = false;
    float scale_ = 1.0f;

    std::vector<Card> cards_;
    int hoveredCard_ = -1;
    bool hoveredClose_ = false;

    WindowActionCallback onSelectWindow_;
    WindowActionCallback onCloseWindow_;
    LeaveCallback onMouseLeave_;
};

} // namespace litedock
