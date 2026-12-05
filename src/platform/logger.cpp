/* SPDX-License-Identifier: GPL-3.0-only
 *
 * PicoStart — Windows 11 Start/search for SynergyOS
 * Derived from "Everything & Power Tools in the Start Menu" by bardelyne
 * https://github.com/bardelyne/start-everything
 */
#include "platform/logger.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <string>

namespace picostart {
namespace {

std::atomic<int> g_level{static_cast<int>(LogLevel::Info)};
std::mutex g_mutex;
FILE* g_file = nullptr;
bool g_triedOpen = false;

void EnsureFile() {
    if (g_triedOpen)
        return;
    g_triedOpen = true;
    wchar_t appData[MAX_PATH]{};
    if (!GetEnvironmentVariableW(L"APPDATA", appData, MAX_PATH) || !appData[0])
        return;
    const std::wstring dir = std::wstring(appData) + L"\\PicoStart";
    CreateDirectoryW(dir.c_str(), nullptr);
    const std::wstring path = dir + L"\\picostart.log";
    _wfopen_s(&g_file, path.c_str(), L"a+, ccs=UTF-8");
}

const wchar_t* LevelName(LogLevel level) {
    switch (level) {
        case LogLevel::Error:
            return L"ERROR";
        case LogLevel::Warn:
            return L"WARN";
        case LogLevel::Info:
            return L"INFO";
        case LogLevel::Debug:
            return L"DEBUG";
    }
    return L"INFO";
}

}  // namespace

void SetLogLevel(LogLevel level) {
    g_level.store(static_cast<int>(level), std::memory_order_relaxed);
}

LogLevel GetLogLevel() {
    return static_cast<LogLevel>(g_level.load(std::memory_order_relaxed));
}

void Log(LogLevel level, const wchar_t* fmt, ...) {
    if (static_cast<int>(level) > g_level.load(std::memory_order_relaxed))
        return;
    wchar_t body[2048]{};
    va_list args;
    va_start(args, fmt);
    _vsnwprintf_s(body, _TRUNCATE, fmt, args);
    va_end(args);

    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t line[2300]{};
    swprintf_s(line, L"[%02u:%02u:%02u.%03u] %ls %ls\n", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
               LevelName(level), body);

    OutputDebugStringW(line);

    std::lock_guard lock(g_mutex);
    EnsureFile();
    if (g_file) {
        fputws(line, g_file);
        fflush(g_file);
    }
}

}  // namespace picostart
