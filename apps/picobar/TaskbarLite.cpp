// TaskbarLite.exe - PicoBar's engine. Picod runs it (--apply --picod) when PicoBar is turned on,
// at login and after Explorer restarts; it applies the look from %APPDATA%\PicoBar\settings.ini
// and exits. The Pico Hub edits that file.
//
// Windows 11 draws the taskbar in XAML, so two things are needed:
//
//  1) Window level: SetWindowCompositionAttribute -> transparent accent, so the taskbar window
//     itself is per-pixel transparent (without it the cleared XAML area can paint opaque), plus
//     DWMWA_BORDER_COLOR = none for the 1px frame border when the separator line is removed.
//  2) XAML level: TaskbarLiteTap.dll (next to this exe) is loaded into explorer with a
//     WH_CALLWNDPROC hook; from inside explorer it attaches to XAML diagnostics and styles the
//     taskbar and the hover-preview background. See TaskbarLiteTap.cpp.
//
// The only resident code is the event-driven TAP inside explorer: no timer, no polling, no extra process.
//
// Writes a short log to %TEMP%\TaskbarLite.log so a failure can be diagnosed.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <dwmapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "settings_ini.h"

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
static const DWORD kColorNone = 0xFFFFFFFE;   // DWMWA_COLOR_NONE
static const wchar_t* kReadyEventName = L"Local\\TaskbarLiteTapReady";
static const WPARAM kTapPing = 0x54424C54;    // must match kTapPing in TaskbarLiteTap.cpp

// Hover-preview backgrounds (shared with TaskbarLiteTap.cpp through the registry).
enum
{
    kPreviewClear = 0,     // see-through
    kPreviewGray = 1,      // Windows' own grey, left untouched
    kPreviewColor = 2      // solid colour painted on the flyout background border
};

// Run modes.
enum
{
    kModeLite = 0,         // apply, inject, exit
    kModeFull = 1          // stay in the notification area
};

struct ACCENT_POLICY { int State; int Flags; unsigned Color; int Anim; };
struct WCAD          { int Attr; void* Data; ULONG Size; };
typedef BOOL (WINAPI* PFN_SWCA)(HWND, WCAD*);

static void Log(const char* fmt, ...)
{
    char buf[400];
    va_list a;
    va_start(a, fmt);
    vsnprintf(buf, sizeof(buf), fmt, a);
    va_end(a);

    wchar_t path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, path)) return;
    if (wcscat_s(path, MAX_PATH, L"TaskbarLite.log") != 0) return;
    HANDLE f = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD w;
    WriteFile(f, buf, (DWORD)lstrlenA(buf), &w, nullptr);
    WriteFile(f, "\r\n", 2, &w, nullptr);
    CloseHandle(f);
}

// --- settings (%APPDATA%\PicoBar\settings.ini, see settings_ini.h) ---------------------------
// The registry keys are read once, to move older settings into the INI file. They are left in place.
static const wchar_t* kCfgKey = L"Software\\TaskbarLite";
static const wchar_t* kLegacyCfgKey = L"Software\\ClearTaskbar";   // settings from the old name
static IniDoc g_ini;              // the file while ReadConfig runs
static bool g_iniMissing = false; // no settings.ini yet: read the registry instead

struct Config
{
    DWORD taskbarColor = 0x000000;
    DWORD taskbarOpacity = 0;          // percent; 0 = fully clear
    bool  removeSeparator = true;
    DWORD previewMode = kPreviewGray;
    DWORD previewColor = 0x000000;
    DWORD previewOpacity = 100;
    DWORD backgroundMode = kModeLite;
    DWORD menuMode = 0;                // 0 = Windows default, 1 = colour
    DWORD menuColor = 0x000000;
    DWORD menuOpacity = 100;
    bool  exists = false;              // false until the menu (or a flag) has been used
};

static bool ReadDwordKey(const wchar_t* key, const wchar_t* name, DWORD* out)
{
    DWORD size = sizeof(*out), type = 0;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_DWORD, &type, out, &size) == ERROR_SUCCESS;
}

static bool ReadDword(const wchar_t* name, DWORD* out)
{
    if (!g_iniMissing) return IniReadDword(&g_ini, name, out);
    return ReadDwordKey(kCfgKey, name, out) || ReadDwordKey(kLegacyCfgKey, name, out);
}

static bool WriteConfig(const Config& c);
static Config ReadConfigValues();

static Config ReadConfig()
{
    wchar_t path[MAX_PATH];
    IniInit(&g_ini);
    g_iniMissing = SettingsFile(path, MAX_PATH) && IniLoadFile(&g_ini, path) == INI_MISSING;
    Config c = ReadConfigValues();
    IniFree(&g_ini);
    if (g_iniMissing && c.exists)
        Log("settings moved from the registry to settings.ini: %s", WriteConfig(c) ? "ok" : "FAILED");
    g_iniMissing = false;
    return c;
}

static Config ReadConfigValues()
{
    Config c;
    c.exists = ReadDword(L"PreviewMode", &c.previewMode);

    DWORD v = 0;
    if (ReadDword(L"TaskbarColor", &v)) c.taskbarColor = v & 0xFFFFFF;
    if (ReadDword(L"TaskbarOpacity", &v)) c.taskbarOpacity = v > 100 ? 100 : v;
    if (ReadDword(L"RemoveSeparator", &v)) c.removeSeparator = v != 0;
    if (ReadDword(L"PreviewColor", &v)) c.previewColor = v & 0xFFFFFF;
    if (ReadDword(L"PreviewOpacity", &v)) c.previewOpacity = v > 100 ? 100 : v;
    if (ReadDword(L"BackgroundMode", &v)) c.backgroundMode = v ? kModeFull : kModeLite;
    if (ReadDword(L"MenuMode", &v)) c.menuMode = v == 1 ? 1 : 0;
    if (ReadDword(L"MenuColor", &v)) c.menuColor = v & 0xFFFFFF;
    if (ReadDword(L"MenuOpacity", &v)) c.menuOpacity = v > 100 ? 100 : v;

    // Old versions only knew Clear and Default; unknown values map to Windows' grey.
    if (c.previewMode != kPreviewClear && c.previewMode != kPreviewColor)
        c.previewMode = kPreviewGray;
    return c;
}

static bool WriteConfig(const Config& c)
{
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    if (!SettingsFolder(dir, MAX_PATH) || !SettingsFile(path, MAX_PATH)) return false;
    CreateDirectoryW(dir, nullptr);

    // Load the file as it is, so comments and keys a person added survive the write.
    IniDoc d;
    IniInit(&d);
    const IniLoadResult loaded = IniLoadFile(&d, path);
    if (loaded == INI_MISSING) IniLoadText(&d, kIniTemplate);
    else if (loaded != INI_OK) { IniFree(&d); return false; }   // unreadable: never overwrite it

    const DWORD sep = c.removeSeparator ? 1u : 0u;
    const DWORD mode = c.previewMode == kPreviewClear || c.previewMode == kPreviewColor
                           ? c.previewMode : kPreviewGray;
    const DWORD bg = c.backgroundMode == kModeFull ? 1u : 0u;
    bool ok = true;
    ok = IniWriteDword(&d, L"TaskbarColor", c.taskbarColor) && ok;
    ok = IniWriteDword(&d, L"TaskbarOpacity", c.taskbarOpacity) && ok;
    ok = IniWriteDword(&d, L"RemoveSeparator", sep) && ok;
    ok = IniWriteDword(&d, L"PreviewMode", mode) && ok;
    ok = IniWriteDword(&d, L"PreviewColor", c.previewColor) && ok;
    ok = IniWriteDword(&d, L"PreviewOpacity", c.previewOpacity) && ok;
    ok = IniWriteDword(&d, L"BackgroundMode", bg) && ok;
    ok = IniWriteDword(&d, L"MenuMode", c.menuMode) && ok;
    ok = IniWriteDword(&d, L"MenuColor", c.menuColor) && ok;
    ok = IniWriteDword(&d, L"MenuOpacity", c.menuOpacity) && ok;
    ok = ok && IniSaveFile(&d, path);
    IniFree(&d);
    return ok;
}

// --- taskbar ------------------------------------------------------------------------------------
// Collect the main taskbar plus every secondary (multi-monitor) taskbar.
static int CollectTaskbars(HWND* out, int max)
{
    int n = 0;
    HWND h = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (h && n < max) out[n++] = h;
    h = nullptr;
    while (n < max && (h = FindWindowExW(nullptr, h, L"Shell_SecondaryTrayWnd", nullptr)) != nullptr)
        out[n++] = h;
    return n;
}

static void ApplyWindowLevel(HWND* bars, int count, bool removeSeparator)
{
    auto swca = (PFN_SWCA)GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetWindowCompositionAttribute");
    if (!swca) Log("SetWindowCompositionAttribute missing");

    for (int i = 0; i < count; i++)
    {
        if (swca)
        {
            ACCENT_POLICY ap = { 2 /*TRANSPARENTGRADIENT*/, 2, 0x00000000, 0 };
            WCAD d = { 19 /*WCA_ACCENT_POLICY*/, &ap, sizeof(ap) };
            if (!swca(bars[i], &d)) Log("SetWindowCompositionAttribute failed on %p", (void*)bars[i]);
        }
        if (!removeSeparator) continue;      // keep the 1px window border as well

        HRESULT hr = DwmSetWindowAttribute(bars[i], DWMWA_BORDER_COLOR, &kColorNone, sizeof(kColorNone));
        if (FAILED(hr)) Log("DwmSetWindowAttribute border failed hr=0x%08X", (unsigned)hr);
    }
}

// Loads the TAP once per process; the hook is installed again after every Explorer restart.
static HMODULE g_tapMod = nullptr;

// The taskbar's app menus (jump lists) live in ShellExperienceHost, an AppContainer process. It
// can only load the TAP and read the settings when "ALL APPLICATION PACKAGES" may read them.
static void GrantAppContainers(const wchar_t* object, SE_OBJECT_TYPE type, DWORD rights,
                               DWORD inherit = NO_INHERITANCE)
{
    PSID sid = nullptr;
    if (!ConvertStringSidToSidW(L"S-1-15-2-1", &sid)) return;

    PACL oldDacl = nullptr, newDacl = nullptr;
    PSECURITY_DESCRIPTOR sd = nullptr;
    DWORD rc = GetNamedSecurityInfoW(object, type, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                                     &oldDacl, nullptr, &sd);
    if (rc == ERROR_SUCCESS)
    {
        EXPLICIT_ACCESSW ea = {};
        ea.grfAccessPermissions = rights;
        ea.grfAccessMode = GRANT_ACCESS;
        ea.grfInheritance = inherit;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_WELL_KNOWN_GROUP;
        ea.Trustee.ptstrName = (LPWSTR)sid;
        rc = SetEntriesInAclW(1, &ea, oldDacl, &newDacl);
        if (rc == ERROR_SUCCESS)
        {
            rc = SetNamedSecurityInfoW((LPWSTR)object, type, DACL_SECURITY_INFORMATION, nullptr,
                                       nullptr, newDacl, nullptr);
            LocalFree(newDacl);
        }
        LocalFree(sd);
    }
    if (rc != ERROR_SUCCESS) Log("could not open %ls to app containers (%lu)", object, rc);
    LocalFree(sid);
}

static bool LoadTap()
{
    if (g_tapMod) return true;

    wchar_t dll[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, dll, MAX_PATH);
    if (!n || n >= MAX_PATH) { Log("GetModuleFileName failed"); return false; }
    wchar_t* slash = wcsrchr(dll, L'\\');
    if (!slash) return false;
    slash[1] = 0;
    if (wcscat_s(dll, MAX_PATH, L"TaskbarLiteTap.dll") != 0) return false;

    GrantAppContainers(dll, SE_FILE_OBJECT, GENERIC_READ | GENERIC_EXECUTE);
    wchar_t cfgDir[MAX_PATH];   // settings.ini is replaced on every save, so the folder's grant is inherited
    if (SettingsFolder(cfgDir, MAX_PATH) && (CreateDirectoryW(cfgDir, nullptr) || GetLastError() == ERROR_ALREADY_EXISTS))
        GrantAppContainers(cfgDir, SE_FILE_OBJECT, GENERIC_READ, SUB_CONTAINERS_AND_OBJECTS_INHERIT);

    g_tapMod = LoadLibraryExW(dll, nullptr,
                              LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (!g_tapMod)
    {
        Log("LoadLibrary(TaskbarLiteTap.dll) failed (%lu)", GetLastError());
        return false;
    }
    if (!GetProcAddress(g_tapMod, "TapHookProc"))
    {
        Log("TapHookProc missing in TaskbarLiteTap.dll");
        return false;
    }
    return true;
}

// Applies window-level transparency, then injects/refreshes the TAP. Safe to call repeatedly.
static bool ApplyLook(const Config& cfg, bool waitForTaskbar)
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    int waited = 0;
    if (!tray && waitForTaskbar)
    {
        while (!(tray = FindWindowW(L"Shell_TrayWnd", nullptr)) && waited < 60)
        {
            Sleep(500);
            waited++;
        }
        if (!tray) { Log("taskbar never appeared"); return false; }
        Sleep(4000);   // fresh login: let the taskbar XAML finish loading
    }
    if (!tray) { Log("taskbar not found"); return false; }

    HWND bars[16];
    const int barCount = CollectTaskbars(bars, 16);
    Log("taskbars: %d", barCount);
    ApplyWindowLevel(bars, barCount, cfg.removeSeparator);

    if (!LoadTap()) return false;
    auto hookProc = (HOOKPROC)GetProcAddress(g_tapMod, "TapHookProc");
    if (!hookProc) return false;

    HANDLE ready = CreateEventW(nullptr, FALSE /*auto-reset*/, FALSE, kReadyEventName);
    if (!ready) { Log("CreateEvent failed (%lu)", GetLastError()); return false; }
    while (WaitForSingleObject(ready, 0) == WAIT_OBJECT_0) {}   // drain a stale signal

    DWORD pid = 0;
    const DWORD tid = GetWindowThreadProcessId(tray, &pid);
    Log("explorer pid %lu tid %lu", pid, tid);

    HHOOK hook = SetWindowsHookExW(WH_CALLWNDPROC, hookProc, g_tapMod, tid);
    if (!hook)
    {
        Log("SetWindowsHookEx failed (%lu)", GetLastError());
        CloseHandle(ready);
        return false;
    }

    // A sent message makes explorer run the hook, which loads the DLL and attaches there.
    bool ok = false;
    for (int i = 0; i < 40 && !ok; i++)
    {
        DWORD_PTR res = 0;
        SendMessageTimeoutW(tray, WM_NULL, kTapPing, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 2000, &res);
        if (WaitForSingleObject(ready, 700) == WAIT_OBJECT_0) ok = true;
    }

    // The TAP pins the DLL in explorer; the hook has done its job either way.
    UnhookWindowsHookEx(hook);
    CloseHandle(ready);

    // Re-apply the window level once more: attaching can make the shell touch its own accent.
    ApplyWindowLevel(bars, barCount, cfg.removeSeparator);
    Log(ok ? "tap attached" : "tap did NOT attach");
    return ok;
}

static void ClearLog(void)
{
    wchar_t path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, path)) return;
    if (wcscat_s(path, MAX_PATH, L"TaskbarLite.log") != 0) return;
    DeleteFileW(path);
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int)
{
    ClearLog();
    Log("---- apply (pid %lu)", GetCurrentProcessId());
    const Config cfg = ReadConfig();   // also moves older registry settings into settings.ini, once
    const bool applied = ApplyLook(cfg, true);
    Log("apply %s", applied ? "ok" : "failed");
    return applied ? 0 : 3;
}
