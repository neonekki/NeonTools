// neonlog.h: one log shared by NeonStart.exe and NeonHook.dll (which runs inside explorer.exe), so a user can send one file:
// %LOCALAPPDATA%\NeonStart\neonstart.log. Each line: local time, process id, who wrote it. Past 1 MB it moves to neonstart.log.old.
// kernel32 only, so the hook DLL can use it too.
#pragma once
#include <windows.h>
#include <stdarg.h>
#include <stdio.h>
#include <wchar.h>

#define NEONSTART_VERSION L"0.10.2"  // keep in step with NeonStart.rc

inline void NeonLog(wchar_t const* who, _Printf_format_string_ wchar_t const* fmt, ...) {
  const DWORD keep = GetLastError();  // callers log GetLastError() after this
  wchar_t dir[MAX_PATH], file[MAX_PATH], old[MAX_PATH];
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", dir, MAX_PATH);
  if (!n || n > MAX_PATH - 40) return;
  wcscat_s(dir, L"\\NeonStart");
  swprintf_s(file, L"%s\\neonstart.log", dir);
  swprintf_s(old, L"%s\\neonstart.log.old", dir);
  wchar_t text[1024], line[1200];
  va_list args;
  va_start(args, fmt);
  _vsnwprintf_s(text, _TRUNCATE, fmt, args);
  va_end(args);
  SYSTEMTIME t;
  GetLocalTime(&t);
  const int len = swprintf_s(line, L"%04u-%02u-%02u %02u:%02u:%02u.%03u [%lu %s] %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute,
                             t.wSecond, t.wMilliseconds, GetCurrentProcessId(), who, text);
  if (IsDebuggerPresent()) OutputDebugStringW(line);  // without one, a stuck listener could hold up explorer
  char utf8[3600];
  const int bytes = len > 0 ? WideCharToMultiByte(CP_UTF8, 0, line, len, utf8, sizeof utf8, nullptr, nullptr) : 0;
  // FILE_APPEND_DATA: lines from NeonStart and explorer land whole, one after another.
  auto open = [&] {
    return CreateFileW(file, FILE_APPEND_DATA | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  };
  HANDLE h = open();
  if (h == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PATH_NOT_FOUND) CreateDirectoryW(dir, nullptr), h = open();
  if (h != INVALID_HANDLE_VALUE) {
    DWORD written;
    LARGE_INTEGER size{};
    WriteFile(h, utf8, DWORD(bytes), &written, nullptr);
    GetFileSizeEx(h, &size);
    CloseHandle(h);
    if (size.QuadPart > 1 << 20) MoveFileExW(file, old, MOVEFILE_REPLACE_EXISTING);
  }
  SetLastError(keep);
}