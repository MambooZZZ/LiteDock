#pragma once

#include <windows.h>
#include <functional>

namespace litedock {

class DockWindow {
public:
    using MessageHandler = std::function<LRESULT(HWND, UINT, WPARAM, LPARAM, bool& handled)>;

    DockWindow() = default;
    ~DockWindow();

    bool Create(HINSTANCE hInst, int x, int y, int width, int height, MessageHandler handler);
    void Destroy();

    HWND Handle() const { return hwnd_; }
    UINT ShellHookMessage() const { return shellHookMsg_; }
    void MoveAndResize(int x, int y, int width, int height, bool topMost);
    void SetVisible(bool visible, bool topMost);
    bool IsVisible() const { return visible_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    UINT shellHookMsg_ = 0;
    bool shellHookRegistered_ = false;
    bool visible_ = true;
    MessageHandler handler_;
};

} // namespace litedock
