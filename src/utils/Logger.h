#pragma once

#include <string>

namespace litedock {

class Logger {
public:
    static void Init(const std::wstring& logFilePath);
    static void Info(const std::wstring& msg);
    static void Error(const std::wstring& msg);
};

} // namespace litedock
