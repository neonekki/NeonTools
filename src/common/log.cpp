#include "common/log.h"
#include "common/paths.h"
#include "common/settings.h"

static int g_level = LOG_OFF;
static const DWORD kMaxLogBytes = 1024 * 1024;

void LogSetLevel(int level) { g_level = level; }
int LogGetLevel() { return g_level; }

static void Write(wchar_t tag, const wchar_t* fmt, va_list args)
{
    const wchar_t* path = PathLogFile();
    if (!path || !*path) return;

    wchar_t msg[1025];
    wvsprintfW(msg, fmt, args);   // wvsprintfW caps output at 1024 characters
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t line[1100];
    wsprintfW(line, L"%04u-%02u-%02u %02u:%02u:%02u.%03u [%c] %s\r\n", t.wYear, t.wMonth, t.wDay,
              t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, tag, msg);
    char utf8[3300];
    int n = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), nullptr, nullptr);
    if (n <= 1) return;

    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    LARGE_INTEGER size;
    if (GetFileSizeEx(f, &size) && size.QuadPart > kMaxLogBytes) {
        // Keep one older file, start a fresh one.
        CloseHandle(f);
        wchar_t old[MAX_PATH + 8];
        lstrcpyW(old, path);
        lstrcatW(old, L".old");
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
        f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE) return;
    }
    DWORD written;
    WriteFile(f, utf8, (DWORD)(n - 1), &written, nullptr);
    CloseHandle(f);
}

void LogError(const wchar_t* fmt, ...)
{
    if (g_level < LOG_ERROR) return;
    va_list a;
    va_start(a, fmt);
    Write(L'E', fmt, a);
    va_end(a);
}

void LogDebug(const wchar_t* fmt, ...)
{
    if (g_level < LOG_DEBUG) return;
    va_list a;
    va_start(a, fmt);
    Write(L'D', fmt, a);
    va_end(a);
}
