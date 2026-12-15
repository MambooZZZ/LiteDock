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
    UINT TaskbarCreatedMessage() const { return taskbarCreatedMsg_; }
    void ReRegisterShellHook();
    void MoveAndResize(int x, int y, int width, int height, bool topMost);
    void SetVisible(bool visible, bool topMost);
    bool SetDesktopAnchored(bool keepBelowApps);
    void DetachDesktopOwner();
    bool IsDesktopAnchored() const { return desktopOwner_ != nullptr; }
    bool IsVisible() const { return visible_; }

    static HWND FindDesktopShellHost();

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND hwnd_ = nullptr;
    HWND desktopOwner_ = nullptr;
    UINT shellHookMsg_ = 0;
    UINT taskbarCreatedMsg_ = 0;
    bool shellHookRegistered_ = false;
    bool visible_ = false;
    MessageHandler handler_;
};

} // namespace litedock
