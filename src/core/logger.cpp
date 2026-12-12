#include "core/logger.h"

#include <windows.h>
#include <shlobj.h>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <share.h>

namespace snowling {

namespace {
std::mutex g_logMutex;
FILE* g_logFile = nullptr;
std::atomic<bool> g_verbose{ false };
std::wstring g_logPath;
} // namespace

void Logger::Init(bool enableInfoLogs) {
    std::lock_guard lock(g_logMutex);
    g_verbose.store(enableInfoLogs, std::memory_order_relaxed);
    if (g_logFile) {
        return;
    }

    PWSTR localAppData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localAppData)) && localAppData) {
        std::wstring baseDir = std::wstring(localAppData) + L"\\Snowling";
        CoTaskMemFree(localAppData);

        CreateDirectoryW(baseDir.c_str(), nullptr);
        std::wstring logDir = baseDir + L"\\logs";
        CreateDirectoryW(logDir.c_str(), nullptr);

        g_logPath = logDir + L"\\snowling.log";
        // Rotate if previous log exceeded 1 MB
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (GetFileAttributesExW(g_logPath.c_str(), GetFileExInfoStandard, &attr)) {
            if (attr.nFileSizeHigh > 0 || attr.nFileSizeLow > 1024 * 1024) {
                std::wstring oldPath = logDir + L"\\snowling.old.log";
                MoveFileExW(g_logPath.c_str(), oldPath.c_str(), MOVEFILE_REPLACE_EXISTING);
            }
        }
        g_logFile = _wfsopen(g_logPath.c_str(), L"a+, ccs=UTF-8", _SH_DENYWR);
    }
}

void Logger::Shutdown() {
    std::lock_guard lock(g_logMutex);
    if (g_logFile) {
        fclose(g_logFile);
        g_logFile = nullptr;
    }
}

void Logger::SetVerbose(bool verbose) {
    std::lock_guard lock(g_logMutex);
    g_verbose.store(verbose, std::memory_order_relaxed);
}

std::wstring Logger::LogFilePath() {
    std::lock_guard lock(g_logMutex);
    return g_logPath;
}

void Logger::Error(const wchar_t* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    Write(LogLevel::Error, fmt, args);
    va_end(args);
}

void Logger::Info(const wchar_t* fmt, ...) {
    if (!g_verbose.load(std::memory_order_relaxed)) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    Write(LogLevel::Info, fmt, args);
    va_end(args);
}

void Logger::Write(LogLevel level, const wchar_t* fmt, va_list args) {
    std::lock_guard lock(g_logMutex);
    if (level == LogLevel::Info && !g_verbose.load(std::memory_order_relaxed)) {
        return;
    }

    SYSTEMTIME st{};
    GetLocalTime(&st);

    wchar_t msg[1024]{};
    _vsnwprintf_s(msg, _TRUNCATE, fmt, args);

    wchar_t line[1200]{};
    const wchar_t* tag = (level == LogLevel::Error) ? L"ERR" : L"INF";
    swprintf_s(line, L"[%04u-%02u-%02u %02u:%02u:%02u.%03u] [%s] %s\n",
               st.wYear, st.wMonth, st.wDay,
               st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               tag, msg);

    OutputDebugStringW(line);
    if (g_logFile) {
        fputws(line, g_logFile);
        fflush(g_logFile);
    }
}

} // namespace snowling
