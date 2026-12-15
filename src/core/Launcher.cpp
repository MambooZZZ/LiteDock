#include "core/Launcher.h"
#include "utils/Logger.h"

#include <shellapi.h>

namespace litedock {

void Launcher::OpenStartMenu() {
    INPUT inputs[2] = {};
    inputs[0].type = INPUT_KEYBOARD;
    inputs[0].ki.wVk = VK_LWIN;
    inputs[1].type = INPUT_KEYBOARD;
    inputs[1].ki.wVk = VK_LWIN;
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, inputs, sizeof(INPUT));
}

void Launcher::FocusOrToggleWindow(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) return;

    HWND fg = GetForegroundWindow();
    if (fg == hwnd && !IsIconic(hwnd)) {
        ShowWindowAsync(hwnd, SW_MINIMIZE);
        return;
    }

    if (IsIconic(hwnd)) {
        ShowWindowAsync(hwnd, SW_RESTORE);
    } else {
        ShowWindowAsync(hwnd, SW_SHOW);
    }

    // Reliably bring target window to foreground even when called from a tool window
    DWORD fgThread = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD curThread = GetCurrentThreadId();
    bool attached = false;
    if (fgThread && fgThread != curThread) {
        attached = AttachThreadInput(curThread, fgThread, TRUE) != FALSE;
    }
    BringWindowToTop(hwnd);
    SetForegroundWindow(hwnd);
    if (attached) {
        AttachThreadInput(curThread, fgThread, FALSE);
    }
}

void Launcher::LaunchNewInstance(const DockItem& item, bool runAsAdmin) {
    // Only true UWP / MSIX AUMIDs (which contain '!') can be launched via shell:AppsFolder\<AUMID>.
    // Win32 apps with custom AUMIDs (e.g. Chrome.UserData.SystemProfile) must launch targetPath directly.
    if (!item.aumid.empty() && item.aumid.find(L'!') != std::wstring::npos && !runAsAdmin) {
        std::wstring appsTarget = L"shell:AppsFolder\\" + item.aumid;
        SHELLEXECUTEINFOW sei = {};
        sei.cbSize = sizeof(sei);
        sei.fMask = SEE_MASK_FLAG_NO_UI;
        sei.lpVerb = L"open";
        sei.lpFile = L"explorer.exe";
        sei.lpParameters = appsTarget.c_str();
        sei.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&sei)) {
            return;
        }
    }

    if (item.targetPath.empty()) return;

    SHELLEXECUTEINFOW sei = {};
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_FLAG_NO_UI;
    sei.lpVerb = runAsAdmin ? L"runas" : L"open";
    sei.lpFile = item.targetPath.c_str();
    sei.lpParameters = item.arguments.empty() ? nullptr : item.arguments.c_str();
    sei.lpDirectory = item.workingDir.empty() ? nullptr : item.workingDir.c_str();
    sei.nShow = SW_SHOWNORMAL;

    if (!ShellExecuteExW(&sei)) {
        Logger::Error(L"Failed to launch: " + item.targetPath);
    }
}

bool Launcher::ActivateOrLaunch(const DockItem& item, bool singleInstance) {
    if (item.kind == DockItemKind::StartMenu) {
        OpenStartMenu();
        return false;
    }

    if ((singleInstance || item.kind == DockItemKind::RunningApp) && !item.windows.empty()) {
        std::vector<HWND> liveWindows;
        liveWindows.reserve(item.windows.size());
        for (HWND h : item.windows) {
            if (h && IsWindow(h)) {
                liveWindows.push_back(h);
            }
        }

        if (!liveWindows.empty()) {
            HWND fg = GetForegroundWindow();
            if (liveWindows.size() > 1) {
                for (size_t i = 0; i < liveWindows.size(); ++i) {
                    if (liveWindows[i] == fg) {
                        HWND next = liveWindows[(i + 1) % liveWindows.size()];
                        FocusOrToggleWindow(next);
                        return false;
                    }
                }
            }
            HWND target = (item.mostRecentWindow && IsWindow(item.mostRecentWindow))
                              ? item.mostRecentWindow
                              : liveWindows.front();
            FocusOrToggleWindow(target);
            return false;
        }

        // All previously tracked windows closed right before the click:
        // if this was a RunningApp icon, do nothing; if PinnedApp, fall through to launch a fresh instance!
        if (item.kind == DockItemKind::RunningApp) {
            return false;
        }
    }

    LaunchNewInstance(item, false);
    return true;
}

} // namespace litedock
