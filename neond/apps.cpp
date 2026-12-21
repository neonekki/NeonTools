#include "apps.h"
#include <shellapi.h>
#include "common/log.h"
#include "common/paths.h"
#include "ini_values.h"
#include <strsafe.h>

static HANDLE g_start;   // NeonStart.exe, watched for its exit

static bool ReadEnabled(const wchar_t* file, bool fallback)
{
    wchar_t path[MAX_PATH];
    if (!ExpandEnvironmentStringsW(file, path, MAX_PATH)) return fallback;
    IniDoc d;
    IniInit(&d);
    bool on = fallback;
    if (IniLoadFile(&d, path) == INI_OK) IniGetBool(&d, L"general", L"enabled", &on);
    IniFree(&d);
    return on;
}

bool AppsInstalled(const wchar_t* folder)
{
    wchar_t exe[MAX_PATH];
    StringCchPrintfW(exe, _countof(exe), L"%s\\%s\\NeonTools.exe", PathExeDir(), folder);
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
}

// An app left out in setup is off, whatever its settings.ini says.
bool AppsStartEnabled() { return AppsInstalled(L"NeonStart") && ReadEnabled(L"%APPDATA%\\NeonStart\\settings.ini", false); }
bool AppsTaskbarEnabled() { return AppsInstalled(L"NeonBar") && ReadEnabled(L"%APPDATA%\\NeonBar\\settings.ini", false); }

// Sets [general] enabled in %APPDATA%\<app>\settings.ini, keeping every other line. onlyIfUnset: leave a value already there.
static bool WriteEnabled(const wchar_t* app, bool on, bool onlyIfUnset)
{
    wchar_t dir[MAX_PATH], path[MAX_PATH], have[8];
    StringCchPrintfW(path, _countof(path), L"%%APPDATA%%\\%s", app);
    if (!ExpandEnvironmentStringsW(path, dir, MAX_PATH)) return false;
    StringCchPrintfW(path, _countof(path), L"%s\\settings.ini", dir);
    IniDoc d;
    IniInit(&d);
    IniLoadResult r = IniLoadFile(&d, path);
    bool ok = r == INI_OK || r == INI_MISSING;
    if (ok && !(onlyIfUnset && IniGet(&d, L"general", L"enabled", have, 8)))
        ok = PathEnsureDir(dir) && IniSetBool(&d, L"general", L"enabled", on) && IniSaveFile(&d, path);
    IniFree(&d);
    return ok;
}

bool AppsSetTaskbarEnabled(bool on) { return WriteEnabled(L"NeonBar", on, false); }

bool AppsDefault(const wchar_t* key, bool* on)
{
    wchar_t path[MAX_PATH];
    StringCchPrintfW(path, _countof(path), L"%s\\defaults.ini", PathExeDir());
    IniDoc d;
    IniInit(&d);
    const bool found = IniLoadFile(&d, path) == INI_OK && IniGetBool(&d, L"apps", key, on);
    IniFree(&d);
    return found;
}

void AppsSeedDefaults()
{
    bool on;
    if (AppsDefault(L"neonstart", &on)) WriteEnabled(L"NeonStart", on, true);
    if (AppsDefault(L"neonbar", &on)) WriteEnabled(L"NeonBar", on, true);
}

static bool Spawn(const wchar_t* exeName, const wchar_t* args, HANDLE* process, DWORD* pid)
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 2];
    StringCchPrintfW(exe, _countof(exe), L"%s\\%s", PathExeDir(), exeName);
    StringCchPrintfW(cmd, _countof(cmd), L"\"%s\" %s", exe, args);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        LogError(L"could not start %s (error %lu)", cmd, GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    if (pid) *pid = pi.dwProcessId;
    if (process) *process = pi.hProcess;
    else CloseHandle(pi.hProcess);
    LogDebug(L"started %s, pid %lu", cmd, pi.dwProcessId);
    return true;
}

bool AppsStartLaunch(const wchar_t* args)
{
    if (g_start && WaitForSingleObject(g_start, 0) == WAIT_TIMEOUT) return true;
    if (g_start) CloseHandle(g_start), g_start = nullptr;
    if (HWND menu = FindWindowW(L"NeonStart.Menu", nullptr)) {   // already running: watch that one
        DWORD pid = 0;
        GetWindowThreadProcessId(menu, &pid);
        g_start = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        LogDebug(L"NeonStart already running, pid %lu, adopted", pid);
        return g_start != nullptr;
    }
    wchar_t full[128];
    StringCchPrintfW(full, _countof(full), L"-child %s", args);
    DWORD pid = 0;
    if (!Spawn(L"NeonStart\\NeonTools.exe", full, &g_start, &pid)) return false;
    AllowSetForegroundWindow(pid);   // -show opens the menu, which needs the focus
    return true;
}

HANDLE AppsStartProcess() { return g_start; }

bool AppsStartExited()
{
    DWORD code = 0;
    GetExitCodeProcess(g_start, &code);
    CloseHandle(g_start);
    g_start = nullptr;
    const bool crashed = code >= 0xC0000000u && code <= 0xCFFFFFFFu;   // NTSTATUS errors; a normal exit is 0
    LogDebug(L"NeonStart exited, code 0x%08lX%s", (unsigned long)code, crashed ? L" (crash)" : L"");
    return crashed;
}

bool AppsStartCommand(WPARAM cmd)
{
    HWND menu = FindWindowW(L"NeonStart.Menu", nullptr);
    return menu && PostMessageW(menu, RegisterWindowMessageW(L"NeonStart.Command"), cmd, 0);
}

bool AppsTaskbarRun(const wchar_t* args)
{
    wchar_t full[128];
    StringCchPrintfW(full, _countof(full), L"%s --neond", args);
    return Spawn(L"NeonBar\\NeonTools.exe", full, nullptr, nullptr);
}
