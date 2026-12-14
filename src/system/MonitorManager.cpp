#include "system/MonitorManager.h"

#include <shellscalingapi.h>

namespace litedock {

namespace {

UINT QueryMonitorDpi(HMONITOR mon) {
    UINT dpiX = 96, dpiY = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, MONITOR_DPI_TYPE, UINT*, UINT*);
    static auto fn = reinterpret_cast<GetDpiForMonitorFn>(
        GetProcAddress(LoadLibraryW(L"Shcore.dll"), "GetDpiForMonitor"));
    if (fn && SUCCEEDED(fn(mon, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) && dpiX > 0) {
        return dpiX;
    }
    return 96;
}

MonitorInfoData BuildInfo(HMONITOR mon, int idx) {
    MonitorInfoData data;
    data.handle = mon;
    data.index = idx;
    MONITORINFOEXW mi = {};
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        data.monitorRect = mi.rcMonitor;
        data.workRect = mi.rcWork;
        data.isPrimary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    } else {
        data.monitorRect = {0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
        data.workRect = data.monitorRect;
        data.isPrimary = true;
    }
    data.dpi = mon ? QueryMonitorDpi(mon) : 96;
    data.scale = static_cast<float>(data.dpi) / 96.0f;

    int w = data.monitorRect.right - data.monitorRect.left;
    int h = data.monitorRect.bottom - data.monitorRect.top;
    data.displayName = L"显示器 " + std::to_wstring(idx + 1) + L" (" +
                       std::to_wstring(w) + L"×" + std::to_wstring(h) +
                       (data.isPrimary ? L" · 主屏)" : L")");
    return data;
}

} // namespace

MonitorInfoData MonitorManager::GetPrimaryMonitor() {
    POINT pt = {0, 0};
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    return BuildInfo(mon, 0);
}

MonitorInfoData MonitorManager::GetMonitorForWindow(HWND hwnd) {
    HMONITOR mon = hwnd ? MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY)
                        : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    return BuildInfo(mon, 0);
}

std::vector<MonitorInfoData> MonitorManager::EnumerateMonitors() {
    std::vector<MonitorInfoData> list;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR hMon, HDC, LPRECT, LPARAM lParam) -> BOOL {
        auto* vec = reinterpret_cast<std::vector<MonitorInfoData>*>(lParam);
        vec->push_back(BuildInfo(hMon, static_cast<int>(vec->size())));
        return TRUE;
    }, reinterpret_cast<LPARAM>(&list));

    if (list.empty()) {
        list.push_back(GetPrimaryMonitor());
    }
    return list;
}

MonitorInfoData MonitorManager::GetTargetMonitor(int targetIndex) {
    if (targetIndex < 0) {
        return GetPrimaryMonitor();
    }
    auto list = EnumerateMonitors();
    if (targetIndex >= 0 && targetIndex < static_cast<int>(list.size())) {
        return list[targetIndex];
    }
    return GetPrimaryMonitor();
}

} // namespace litedock
