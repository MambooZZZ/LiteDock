#include "utils/Logger.h"
#include "utils/Win32Helpers.h"

#include <windows.h>
#include <fstream>
#include <mutex>

namespace litedock {

namespace {
std::mutex g_logMutex;
std::wstring g_logPath;

void WriteLine(const wchar_t* level, const std::wstring& msg) {
    SYSTEMTIME st = {};
    GetLocalTime(&st);
    wchar_t prefix[64] = {};
    swprintf_s(prefix, L"[%02d:%02d:%02d.%03d][%s] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds, level);
    std::wstring line = std::wstring(prefix) + msg + L"\r\n";

    OutputDebugStringW(line.c_str());

    std::lock_guard<std::mutex> lock(g_logMutex);
    if (!g_logPath.empty()) {
        std::ofstream ofs(g_logPath, std::ios::binary | std::ios::app);
        if (ofs) {
            std::string utf8 = WideToUtf8(line);
            ofs.write(utf8.data(), static_cast<std::streamsize>(utf8.size()));
        }
    }
}
} // namespace

void Logger::Init(const std::wstring& logFilePath) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logPath = logFilePath;
}

void Logger::Info(const std::wstring& msg) {
#ifdef _DEBUG
    WriteLine(L"INFO", msg);
#else
    (void)msg;
#endif
}

void Logger::Error(const std::wstring& msg) {
    WriteLine(L"ERROR", msg);
}

} // namespace litedock
