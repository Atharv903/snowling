#pragma once

#include <string>

namespace snowling {

enum class LogLevel {
    Error = 0,
    Info  = 1
};

// Errors-only file logger in %LOCALAPPDATA%\Snowling\logs\snowling.log.
// Info logs are suppressed unless verbose/diagnostic mode is enabled.
class Logger {
public:
    static void Init(bool enableInfoLogs = false);
    static void Shutdown();
    static void SetVerbose(bool verbose);

    static void Error(const wchar_t* fmt, ...);
    static void Info(const wchar_t* fmt, ...);
    static std::wstring LogFilePath();

private:
    static void Write(LogLevel level, const wchar_t* fmt, va_list args);
};

} // namespace snowling
