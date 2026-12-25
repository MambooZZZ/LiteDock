#include "app/DockController.h"
#include "system/TaskbarController.h"
#include "utils/Logger.h"
#include "utils/Win32Helpers.h"

#include <windows.h>
#include <objbase.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>

namespace {

void WriteCrashDiagnostic(EXCEPTION_POINTERS* ep) {
    wchar_t exePath[MAX_PATH] = {};
    if (GetModuleFileNameW(nullptr, exePath, MAX_PATH) == 0) return;
    wchar_t* slash = wcsrchr(exePath, L'\\');
    if (slash) *(slash + 1) = L'\0';
    wchar_t logPath[MAX_PATH] = {};
    swprintf_s(logPath, L"%sLiteDock_crash.log", exePath);

    HANDLE hf = CreateFileW(logPath, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                            OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return;

    SYSTEMTIME st = {};
    GetLocalTime(&st);
    DWORD code = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionCode : 0;
    void* addr = (ep && ep->ExceptionRecord) ? ep->ExceptionRecord->ExceptionAddress : nullptr;

    HMODULE mod = nullptr;
    wchar_t modName[MAX_PATH] = L"unknown";
    uintptr_t rva = 0;
    if (addr && GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                   static_cast<LPCWSTR>(addr), &mod) && mod) {
        GetModuleFileNameW(mod, modName, MAX_PATH);
        rva = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
    }

    char buf[512] = {};
    int n = sprintf_s(buf, "[%04d-%02d-%02d %02d:%02d:%02d] CRASH code=0x%08lX addr=%p rva=0x%llX mod=%ls\r\n",
                      st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
                      code, addr, static_cast<unsigned long long>(rva), modName);
    if (n > 0) {
        DWORD written = 0;
        WriteFile(hf, buf, static_cast<DWORD>(n), &written, nullptr);
    }
    CloseHandle(hf);
}

LONG WINAPI UnhandledExceptionRestore(EXCEPTION_POINTERS* ep) {
    WriteCrashDiagnostic(ep);
    litedock::TaskbarController::EmergencyRestoreIfNeeded();
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR lpCmdLine, int) {
    // Handle brief helper sub-commands (isolated file picker & elevated Task Scheduler auto-start)
    if (lpCmdLine && lpCmdLine[0] != L'\0') {
        if (wcsstr(lpCmdLine, L"--pick-apps") != nullptr) {
            return litedock::RunFilePickerHelper(litedock::FilePickerMode::AppsMulti);
        }
        if (wcsstr(lpCmdLine, L"--pick-icon") != nullptr) {
            return litedock::RunFilePickerHelper(litedock::FilePickerMode::IconSingle);
        }
        if (wcsstr(lpCmdLine, L"--set-autostart-on") != nullptr) {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            bool ok = litedock::SetAutoStartTaskDirect(true);
            if (SUCCEEDED(hr)) CoUninitialize();
            return ok ? 0 : 1;
        }
        if (wcsstr(lpCmdLine, L"--set-autostart-off") != nullptr) {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
            bool ok = litedock::SetAutoStartTaskDirect(false);
            if (SUCCEEDED(hr)) CoUninitialize();
            return ok ? 0 : 1;
        }
        if (const wchar_t* waitArg = wcsstr(lpCmdLine, L"--wait-pid ")) {
            DWORD oldPid = wcstoul(waitArg + 11, nullptr, 10);
            if (oldPid != 0 && oldPid != GetCurrentProcessId()) {
                HANDLE hOld = OpenProcess(SYNCHRONIZE, FALSE, oldPid);
                if (hOld) {
                    WaitForSingleObject(hOld, 5000);
                    CloseHandle(hOld);
                }
            }
        }
    }

    // Enforce single instance (with brief retry when handing off from a restarting instance)
    const bool isRestartHandoff = (lpCmdLine && wcsstr(lpCmdLine, L"--wait-pid ") != nullptr);
    HANDLE mutex = nullptr;
    for (int attempt = 0; attempt < (isRestartHandoff ? 20 : 1); ++attempt) {
        mutex = CreateMutexW(nullptr, TRUE, L"Local\\LiteDock_SingleInstance_Mutex");
        if (mutex && GetLastError() != ERROR_ALREADY_EXISTS) {
            break;
        }
        if (mutex) {
            CloseHandle(mutex);
            mutex = nullptr;
        }
        if (isRestartHandoff) {
            Sleep(100);
        }
    }
    if (!mutex) {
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
