#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace litedock {

struct MonitorInfoData {
    HMONITOR handle = nullptr;
    RECT monitorRect = {};
    RECT workRect = {};
    UINT dpi = 96;
    float scale = 1.0f;
    bool isPrimary = false;
    int index = 0;
    std::wstring displayName;
};

class MonitorManager {
public:
    static MonitorInfoData GetPrimaryMonitor();
    static MonitorInfoData GetMonitorForWindow(HWND hwnd);
    static std::vector<MonitorInfoData> EnumerateMonitors();
    // targetIndex: -1 = primary monitor, >= 0 = specific monitor index from EnumerateMonitors()
    static MonitorInfoData GetTargetMonitor(int targetIndex);
};

} // namespace litedock
