#include "common/paths.h"
#include <shlobj.h>
#include <knownfolders.h>

static wchar_t g_exeDir[MAX_PATH];
static wchar_t g_settingsDir[MAX_PATH];
static wchar_t g_settingsFile[MAX_PATH];
static wchar_t g_logFile[MAX_PATH];
static wchar_t g_stateFile[MAX_PATH];
static bool g_overridden;

static bool KnownFolder(REFKNOWNFOLDERID id, wchar_t* out, int cch)
{
    PWSTR p = nullptr;
    bool ok = SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && lstrlenW(p) < cch;
    if (ok) lstrcpyW(out, p);
    CoTaskMemFree(p);
    return ok;
}

static void StripLastComponent(wchar_t* path)
{
    wchar_t* slash = nullptr;
    for (wchar_t* p = path; *p; p++) if (*p == L'\\' || *p == L'/') slash = p;
    if (slash) *slash = 0;
}

static bool Join(wchar_t* out, int cch, const wchar_t* a, const wchar_t* b)
{
    if (lstrlenW(a) + 1 + lstrlenW(b) >= cch) return false;
    lstrcpyW(out, a);
    lstrcatW(out, L"\\");
    lstrcatW(out, b);
    return true;
}

bool PathsInit(const wchar_t* settingsOverride)
{
    DWORD n = GetModuleFileNameW(nullptr, g_exeDir, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) return false;
    StripLastComponent(g_exeDir);

    if (settingsOverride && *settingsOverride) {
        DWORD m = GetFullPathNameW(settingsOverride, MAX_PATH, g_settingsFile, nullptr);
        if (m == 0 || m >= MAX_PATH) return false;
        lstrcpyW(g_settingsDir, g_settingsFile);
        StripLastComponent(g_settingsDir);
        g_overridden = true;
    } else {
        wchar_t appData[MAX_PATH];
        if (!KnownFolder(FOLDERID_RoamingAppData, appData, MAX_PATH)) return false;
        if (!Join(g_settingsDir, MAX_PATH, appData, L"NeonSnip")) return false;
        if (!Join(g_settingsFile, MAX_PATH, g_settingsDir, L"settings.ini")) return false;
    }
    return Join(g_logFile, MAX_PATH, g_settingsDir, L"neonsnip.log") &&
           Join(g_stateFile, MAX_PATH, g_settingsDir, L"state.ini");
}

const wchar_t* PathExeDir() { return g_exeDir; }
const wchar_t* PathSettingsDir() { return g_settingsDir; }
const wchar_t* PathSettingsFile() { return g_settingsFile; }
const wchar_t* PathLogFile() { return g_logFile; }
const wchar_t* PathStateFile() { return g_stateFile; }
bool PathSettingsOverridden() { return g_overridden; }

bool PathExpandFolder(const wchar_t* in, wchar_t* out, int cch)
{
    wchar_t tmp[MAX_PATH * 2];
    const wchar_t* token = L"%PICTURES%";
    int tl = lstrlenW(token);
    if (lstrlenW(in) >= tl && CompareStringOrdinal(in, tl, token, tl, TRUE) == CSTR_EQUAL) {
        wchar_t pics[MAX_PATH];
        if (!KnownFolder(FOLDERID_Pictures, pics, MAX_PATH)) return false;
        if (lstrlenW(pics) + lstrlenW(in + tl) >= ARRAYSIZE(tmp)) return false;
        lstrcpyW(tmp, pics);
        lstrcatW(tmp, in + tl);
    } else {
        if (lstrlenW(in) >= ARRAYSIZE(tmp)) return false;
        lstrcpyW(tmp, in);
    }
    DWORD n = ExpandEnvironmentStringsW(tmp, out, (DWORD)cch);
    return n != 0 && n <= (DWORD)cch;
}

bool PathEnsureDir(const wchar_t* dir)
{
    int r = SHCreateDirectoryExW(nullptr, dir, nullptr);
    return r == ERROR_SUCCESS || r == ERROR_ALREADY_EXISTS || r == ERROR_FILE_EXISTS;
}
