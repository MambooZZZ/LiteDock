#include "app/DockController.h"
#include "system/TaskbarController.h"
#include "utils/Logger.h"

#include <windows.h>
#include <objbase.h>
#include <cstdlib>

namespace {

LONG WINAPI UnhandledExceptionRestore(EXCEPTION_POINTERS*) {
    litedock::TaskbarController::EmergencyRestoreIfNeeded();
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int) {
    // Enforce single instance
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\LiteDock_SingleInstance_Mutex");
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    // Per-Monitor V2 DPI awareness
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Safety net: always restore Windows taskbar if LiteDock exits abnormally
    std::atexit(litedock::TaskbarController::EmergencyRestoreIfNeeded);
    SetUnhandledExceptionFilter(UnhandledExceptionRestore);

    HRESULT comHr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);

    {
        litedock::DockController controller;
        if (!controller.Initialize(hInst)) {
            litedock::Logger::Error(L"LiteDock failed to initialize.");
            litedock::TaskbarController::EmergencyRestoreIfNeeded();
            if (SUCCEEDED(comHr)) CoUninitialize();
            CloseHandle(mutex);
            return 1;
        }

        // Pure event-driven Win32 message loop (0.0% CPU when idle)
        MSG msg = {};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        controller.Shutdown();
    }

    if (SUCCEEDED(comHr)) CoUninitialize();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
