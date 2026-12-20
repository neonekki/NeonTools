// TaskbarLite.exe - applies the chosen taskbar look and either exits (lite mode) or stays in the
// notification area and keeps it applied (full mode).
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
// Lite mode (default): apply, inject the TAP, exit. The only resident code is the event-driven
// TAP inside explorer - no timer, no polling, no extra process.
//
// Full mode: a hidden window plus a notification-area icon stays alive and re-applies the look
// whenever Explorer restarts (the shell broadcasts "TaskbarCreated"). It uses no polling; the
// only timer is a short retry after a failed attach. Right-click the icon for setup, apply,
// mode switching or exit.
//
// The menu lives in TaskbarLiteSetup.exe (WinUI 3) when it is installed; this exe asks it once
// on the first run and otherwise only applies settings. The small built-in dialog stays as a
// fallback, so the tool still works as just these two files.
//
// Startup: the login entry is HKCU\...\CurrentVersion\Run -> "TaskbarLite.exe" --background in
// full mode, or "TaskbarLite.exe" --startup in lite mode.
//
//   TaskbarLite.exe                        open the setup window (what a double-click does)
//   TaskbarLite.exe --apply                apply the saved look without opening setup
//   TaskbarLite.exe --setup                show the menu
//   TaskbarLite.exe --mode lite|full       choose the run mode
//   TaskbarLite.exe --background           run the resident notification-area app
//   TaskbarLite.exe --stop-background      stop the resident app
//   TaskbarLite.exe --preview <style>      clear | default | RRGGBB
//   TaskbarLite.exe --preview-opacity <0-100>
//   TaskbarLite.exe --taskbar <colour>     clear | RRGGBB
//   TaskbarLite.exe --opacity <0-100>      taskbar background opacity
//   TaskbarLite.exe --separator <on|off>   keep (on) or remove (off) the top separator line
//   TaskbarLite.exe --menu <style>         default | RRGGBB, for the taskbar and Start button menus
//   TaskbarLite.exe --menu-opacity <0-100> opacity of those menus
//   TaskbarLite.exe --install              apply and confirm (used by "Enable startup.bat")
//   TaskbarLite.exe --uninstall            stop the tray app and remove the login entry
//   TaskbarLite.exe --startup              what the login entry runs in lite mode
//   ... --picod                             run by Picod (Pico): lite mode, and leave the login
//                                          entry alone, since Picod owns startup and re-applies
//                                          the look after Explorer restarts
//
// Writes a short log to %TEMP%\TaskbarLite.log so a failure can be diagnosed.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <aclapi.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <sddl.h>
#include <shellapi.h>
#include <uxtheme.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

#include "resource.h"
#include "settings_ini.h"

// Themed common controls in the built-in dialog.
#pragma comment(linker, "/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' " \
                        "version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' " \
                        "language='*'\"")

#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
static const DWORD kColorNone = 0xFFFFFFFE;   // DWMWA_COLOR_NONE
static const wchar_t* kReadyEventName = L"Local\\TaskbarLiteTapReady";
static const WPARAM kTapPing = 0x54424C54;    // must match kTapPing in TaskbarLiteTap.cpp

// The resident full-mode app.
static const wchar_t* kBackgroundClass = L"TaskbarLiteBackground";
static const wchar_t* kBackgroundMutex = L"Local\\TaskbarLiteBackground";
static const UINT kTrayCallback = WM_APP + 1;
static const UINT kTrayReload = WM_APP + 2;
static const UINT_PTR kRetryTimer = 1;
static const UINT_PTR kTrayTimer = 2;
static const UINT kTrayId = 1;
static UINT g_taskbarCreated = 0;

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

static void DescribeTaskbar(const Config& c, wchar_t* out, size_t cch)
{
    if (c.taskbarOpacity == 0)
        wcscpy_s(out, cch, L"fully clear");
    else
        _snwprintf_s(out, cch, _TRUNCATE, L"#%06X at %lu%%",
                     (unsigned)(c.taskbarColor & 0xFFFFFFu), (unsigned)c.taskbarOpacity);
}

static void DescribePreview(const Config& c, wchar_t* out, size_t cch)
{
    if (c.previewMode == kPreviewClear)
        wcscpy_s(out, cch, L"clear (see-through)");
    else if (c.previewMode == kPreviewColor)
        _snwprintf_s(out, cch, _TRUNCATE, L"#%06X at %lu%%",
                     (unsigned)(c.previewColor & 0xFFFFFFu), (unsigned)c.previewOpacity);
    else
        wcscpy_s(out, cch, L"Windows default");
}

static const wchar_t* DescribeMode(DWORD mode)
{
    return mode == kModeFull ? L"full (notification-area app)" : L"lite (apply and exit)";
}

// --- command line -------------------------------------------------------------------------------
// A flag only counts as a whole word, so "--install" does not match inside another argument.
static bool HasArg(LPCWSTR cmd, const wchar_t* flag)
{
    if (!cmd) return false;
    const size_t n = wcslen(flag);
    for (const wchar_t* p = cmd; (p = wcsstr(p, flag)) != nullptr; p += n)
    {
        const wchar_t before = (p == cmd) ? L' ' : p[-1];
        const wchar_t after = p[n];
        if ((before == L' ' || before == L'\t' || before == L'"') &&
            (after == 0 || after == L' ' || after == L'\t' || after == L'='))
            return true;
    }
    return false;
}

// Reads the word after a flag, honouring quotes. Returns false when the flag is not there.
// The flag must be a whole word, so --menu does not match inside --menu-opacity.
static bool ValueAfter(LPCWSTR cmd, const wchar_t* flag, wchar_t* out, size_t cch)
{
    if (!cmd) return false;
    const size_t len = wcslen(flag);
    const wchar_t* p = cmd;
    for (; (p = wcsstr(p, flag)) != nullptr; p += len)
    {
        const wchar_t before = (p == cmd) ? L' ' : p[-1];
        const wchar_t after = p[len];
        if ((before == L' ' || before == L'\t' || before == L'"') &&
            (after == 0 || after == L' ' || after == L'\t' || after == L'='))
            break;
    }
    if (!p) return false;
    p += len;
    while (*p == L' ' || *p == L'\t' || *p == L'=') p++;

    size_t n = 0;
    if (*p == L'"')
    {
        for (++p; *p && *p != L'"' && n + 1 < cch; p++) out[n++] = *p;
    }
    else
    {
        while (*p && *p != L' ' && *p != L'\t' && n + 1 < cch) out[n++] = *p++;
    }
    out[n] = 0;
    return n > 0;
}

static bool ParseHex(const wchar_t* token, DWORD* rgb)
{
    const wchar_t* p = token[0] == L'#' ? token + 1 : token;
    if (wcslen(p) != 6) return false;
    wchar_t* end = nullptr;
    const unsigned long v = wcstoul(p, &end, 16);
    if (!end || *end) return false;
    *rgb = (DWORD)(v & 0xFFFFFFul);
    return true;
}

// 0 = not given, 1 = parsed, -1 = bad value. Accepts --preview and --preview-color, plus a
// 6-digit hex colour on either of them.
static int ParsePreviewArg(LPCWSTR cmd, DWORD* mode, DWORD* color)
{
    const wchar_t* p = cmd;
    while (p && *p)
    {
        p = wcsstr(p, L"--preview");
        if (!p) return 0;

        const wchar_t* name = p + 9;                       // past "--preview"
        if (wcsncmp(name, L"-color", 6) == 0) name += 6;
        if (*name != L' ' && *name != L'\t' && *name != L'=') { p += 9; continue; }

        while (*name == L' ' || *name == L'\t' || *name == L'=') name++;
        wchar_t token[32] = {};
        int n = 0;
        if (*name == L'"')
        {
            for (++name; *name && *name != L'"' && n < 31; name++) token[n++] = *name;
        }
        else
        {
            while (*name && *name != L' ' && *name != L'\t' && n < 31) token[n++] = *name++;
        }
        if (!n) return -1;

        if (_wcsicmp(token, L"clear") == 0 || _wcsicmp(token, L"none") == 0)
        {
            *mode = kPreviewClear;
            return 1;
        }
        if (_wcsicmp(token, L"default") == 0 || _wcsicmp(token, L"gray") == 0 ||
            _wcsicmp(token, L"grey") == 0 || _wcsicmp(token, L"windows") == 0)
        {
            *mode = kPreviewGray;
            return 1;
        }

        DWORD rgb = 0;
        if (ParseHex(token, &rgb))
        {
            *mode = kPreviewColor;
            *color = rgb;
            return 1;
        }
        return -1;
    }
    return 0;
}

// 0 = not given, 1 = parsed, -1 = bad value. Accepts --mode lite|full, --lite and --full.
static int ParseModeArg(LPCWSTR cmd, DWORD* mode)
{
    wchar_t token[16];
    if (ValueAfter(cmd, L"--mode", token, _countof(token)))
    {
        if (_wcsicmp(token, L"lite") == 0) { *mode = kModeLite; return 1; }
        if (_wcsicmp(token, L"full") == 0) { *mode = kModeFull; return 1; }
        return -1;
    }
    if (HasArg(cmd, L"--full")) { *mode = kModeFull; return 1; }
    if (HasArg(cmd, L"--lite")) { *mode = kModeLite; return 1; }
    return 0;
}

// --- built-in menu (fallback when TaskbarLiteSetup.exe is not installed) ------------------------
static Config g_cfg;
static bool g_startup = true;

static HBRUSH g_darkBrush = nullptr;
static const COLORREF kDarkBg = RGB(32, 32, 32);
static const COLORREF kDarkText = RGB(255, 255, 255);

typedef BOOL (WINAPI* PFN_ALLOW_DARK)(HWND, BOOL);
static PFN_ALLOW_DARK g_allowDark = nullptr;   // uxtheme ordinal 133, null when unavailable

// The dark brushes are only used when the controls themselves really went dark; otherwise the
// dialog stays on the normal light theme instead of ending up white-on-white.
static void InitDarkMode()
{
    HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;

    // Undocumented but long-stable: 135 = SetPreferredAppMode, 133 = AllowDarkModeForWindow.
    auto setPreferredAppMode = (int(WINAPI*)(int))GetProcAddress(ux, MAKEINTRESOURCEA(135));
    g_allowDark = (PFN_ALLOW_DARK)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    if (!setPreferredAppMode || !g_allowDark) { g_allowDark = nullptr; return; }

    setPreferredAppMode(2);                      // ForceDark
    g_darkBrush = CreateSolidBrush(kDarkBg);
}

static BOOL CALLBACK DarkenChild(HWND child, LPARAM)
{
    if (g_allowDark) g_allowDark(child, TRUE);   // per control, or the theme stays light
    SetWindowTheme(child, L"DarkMode_Explorer", nullptr);
    return TRUE;
}

static void DarkenDialog(HWND dlg)
{
    if (!g_darkBrush) return;

    const BOOL on = TRUE;
    DwmSetWindowAttribute(dlg, DWMWA_USE_IMMERSIVE_DARK_MODE, &on, sizeof(on));
    if (g_allowDark) g_allowDark(dlg, TRUE);
    SetWindowTheme(dlg, L"DarkMode_Explorer", nullptr);
    EnumChildWindows(dlg, DarkenChild, 0);
}

static void SetColourEdit(HWND dlg, int id, DWORD rgb)
{
    wchar_t hex[16];
    _snwprintf_s(hex, _countof(hex), _TRUNCATE, L"%06X", (unsigned)(rgb & 0xFFFFFFu));
    SetDlgItemTextW(dlg, id, hex);
}

static bool ReadColourEdit(HWND dlg, int id, DWORD* rgb)
{
    wchar_t hex[16] = {};
    GetDlgItemTextW(dlg, id, hex, _countof(hex));
    return ParseHex(hex, rgb);
}

static bool ReadOpacityEdit(HWND dlg, int id, DWORD* out)
{
    wchar_t buf[16] = {};
    GetDlgItemTextW(dlg, id, buf, _countof(buf));
    wchar_t* end = nullptr;
    const unsigned long v = wcstoul(buf, &end, 10);
    if (!end || *end || buf[0] == 0 || v > 100) return false;
    *out = (DWORD)v;
    return true;
}

static void SetOpacityEdit(HWND dlg, int id, DWORD value)
{
    wchar_t buf[16];
    _snwprintf_s(buf, _countof(buf), _TRUNCATE, L"%lu", (unsigned)value);
    SetDlgItemTextW(dlg, id, buf);
}

static COLORREF ToColorRef(DWORD rgb)
{
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}

static DWORD FromColorRef(COLORREF c)
{
    return ((DWORD)GetRValue(c) << 16) | ((DWORD)GetGValue(c) << 8) | (DWORD)GetBValue(c);
}

static INT_PTR CALLBACK SetupProc(HWND dlg, UINT msg, WPARAM wp, LPARAM)
{
    switch (msg)
    {
    case WM_INITDIALOG:
    {
        DarkenDialog(dlg);

        const bool solid = g_cfg.taskbarOpacity > 0;
        CheckRadioButton(dlg, IDC_TASKBAR_CLEAR, IDC_TASKBAR_COLOR,
                         solid ? IDC_TASKBAR_COLOR : IDC_TASKBAR_CLEAR);
        SetColourEdit(dlg, IDC_TASKBAR_COLOR_EDIT, g_cfg.taskbarColor);
        SetOpacityEdit(dlg, IDC_OPACITY_EDIT, g_cfg.taskbarOpacity);
        CheckDlgButton(dlg, IDC_SEPARATOR, g_cfg.removeSeparator ? BST_CHECKED : BST_UNCHECKED);

        const int preview = g_cfg.previewMode == kPreviewClear ? IDC_PREVIEW_CLEAR
                          : g_cfg.previewMode == kPreviewColor ? IDC_PREVIEW_COLOR
                          : IDC_PREVIEW_GRAY;
        CheckRadioButton(dlg, IDC_PREVIEW_CLEAR, IDC_PREVIEW_COLOR, preview);
        SetColourEdit(dlg, IDC_PREVIEW_COLOR_EDIT, g_cfg.previewColor);
        SetOpacityEdit(dlg, IDC_PREVIEW_OPACITY_EDIT, g_cfg.previewOpacity);

        CheckDlgButton(dlg, IDC_STARTUP, g_startup ? BST_CHECKED : BST_UNCHECKED);
        CheckRadioButton(dlg, IDC_MODE_LITE, IDC_FULL_MODE,
                         g_cfg.backgroundMode == kModeFull ? IDC_FULL_MODE : IDC_MODE_LITE);
        return TRUE;
    }

    case WM_CTLCOLORDLG:
        return g_darkBrush ? (INT_PTR)g_darkBrush : FALSE;

    case WM_CTLCOLOREDIT:
        if (g_darkBrush)
        {
            SetTextColor((HDC)wp, kDarkText);
            SetBkColor((HDC)wp, kDarkBg);
            SetBkMode((HDC)wp, OPAQUE);
            return (INT_PTR)g_darkBrush;
        }
        return FALSE;

    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        if (g_darkBrush)
        {
            SetTextColor((HDC)wp, kDarkText);          // white labels on the dark background
            SetBkColor((HDC)wp, kDarkBg);
            SetBkMode((HDC)wp, TRANSPARENT);
            return (INT_PTR)g_darkBrush;
        }
        return FALSE;

    case WM_COMMAND:
        switch (LOWORD(wp))
        {
        case IDC_TASKBAR_COLOR_PICK:
        {
            if (HIWORD(wp) != BN_CLICKED) return TRUE;
            DWORD rgb = g_cfg.taskbarColor;
            ReadColourEdit(dlg, IDC_TASKBAR_COLOR_EDIT, &rgb);

            COLORREF custom[16] = {};
            CHOOSECOLORW cc = {};
            cc.lStructSize = sizeof(cc);
            cc.hwndOwner = dlg;
            cc.rgbResult = ToColorRef(rgb);
            cc.lpCustColors = custom;
            cc.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (ChooseColorW(&cc))
            {
                g_cfg.taskbarColor = FromColorRef(cc.rgbResult);
                SetColourEdit(dlg, IDC_TASKBAR_COLOR_EDIT, g_cfg.taskbarColor);
                CheckRadioButton(dlg, IDC_TASKBAR_CLEAR, IDC_TASKBAR_COLOR, IDC_TASKBAR_COLOR);
            }
            return TRUE;
        }

        case IDC_PREVIEW_COLOR_PICK:
        {
            if (HIWORD(wp) != BN_CLICKED) return TRUE;
            DWORD rgb = g_cfg.previewColor;
            ReadColourEdit(dlg, IDC_PREVIEW_COLOR_EDIT, &rgb);

            COLORREF custom[16] = {};
            CHOOSECOLORW cc = {};
            cc.lStructSize = sizeof(cc);
            cc.hwndOwner = dlg;
            cc.rgbResult = ToColorRef(rgb);
            cc.lpCustColors = custom;
            cc.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (ChooseColorW(&cc))
            {
                g_cfg.previewColor = FromColorRef(cc.rgbResult);
                SetColourEdit(dlg, IDC_PREVIEW_COLOR_EDIT, g_cfg.previewColor);
                CheckRadioButton(dlg, IDC_PREVIEW_CLEAR, IDC_PREVIEW_COLOR, IDC_PREVIEW_COLOR);
            }
            return TRUE;
        }

        case IDOK:
        {
            const bool solid = IsDlgButtonChecked(dlg, IDC_TASKBAR_COLOR) == BST_CHECKED;
            DWORD taskbarColor = g_cfg.taskbarColor;
            DWORD opacity = 0;

            if (solid)
            {
                if (!ReadColourEdit(dlg, IDC_TASKBAR_COLOR_EDIT, &taskbarColor))
                {
                    MessageBoxW(dlg, L"Enter a 6-digit hex colour for the taskbar, for example 101010.",
                                L"TaskbarLite", MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
                if (!ReadOpacityEdit(dlg, IDC_OPACITY_EDIT, &opacity))
                {
                    MessageBoxW(dlg, L"Taskbar opacity must be a whole number from 0 to 100.",
                                L"TaskbarLite", MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
            }

            const bool wantPreviewColor = IsDlgButtonChecked(dlg, IDC_PREVIEW_COLOR) == BST_CHECKED;
            DWORD previewColor = g_cfg.previewColor;
            DWORD previewOpacity = g_cfg.previewOpacity;
            if (wantPreviewColor)
            {
                if (!ReadColourEdit(dlg, IDC_PREVIEW_COLOR_EDIT, &previewColor))
                {
                    MessageBoxW(dlg, L"Enter a 6-digit hex colour for the hover preview, for example 000000.",
                                L"TaskbarLite", MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
                if (!ReadOpacityEdit(dlg, IDC_PREVIEW_OPACITY_EDIT, &previewOpacity))
                {
                    MessageBoxW(dlg, L"Hover preview opacity must be a whole number from 0 to 100.",
                                L"TaskbarLite", MB_OK | MB_ICONWARNING);
                    return TRUE;
                }
            }

            g_cfg.taskbarColor = taskbarColor & 0xFFFFFF;
            g_cfg.taskbarOpacity = opacity;
            g_cfg.removeSeparator = IsDlgButtonChecked(dlg, IDC_SEPARATOR) == BST_CHECKED;
            g_cfg.previewMode = IsDlgButtonChecked(dlg, IDC_PREVIEW_CLEAR) == BST_CHECKED ? kPreviewClear
                              : wantPreviewColor ? kPreviewColor
                              : kPreviewGray;
            g_cfg.previewColor = previewColor & 0xFFFFFF;
            g_cfg.previewOpacity = previewOpacity;
            g_cfg.backgroundMode = IsDlgButtonChecked(dlg, IDC_FULL_MODE) == BST_CHECKED
                                       ? kModeFull : kModeLite;
            g_startup = IsDlgButtonChecked(dlg, IDC_STARTUP) == BST_CHECKED;
            EndDialog(dlg, IDOK);
            return TRUE;
        }

        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

static bool ShowSetup(HINSTANCE inst)
{
    InitDarkMode();
    const bool ok = DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_SETUP), nullptr, SetupProc, 0) == IDOK;
    if (g_darkBrush) { DeleteObject(g_darkBrush); g_darkBrush = nullptr; }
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

// --- login entry (HKCU, no admin needed) --------------------------------------------------------
static const wchar_t* kRunKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* kRunValue = L"TaskbarLite";
static const wchar_t* kLegacyRunValue = L"ClearTaskbar";

static bool ReadRunEntry(const wchar_t* name, wchar_t* out, DWORD cch)
{
    DWORD size = cch * sizeof(wchar_t);
    DWORD type = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kRunKey, name, RRF_RT_REG_SZ, &type, out, &size) != ERROR_SUCCESS)
        return false;
    return true;
}

static bool HasRunEntry()
{
    wchar_t existing[MAX_PATH + 32] = {};
    return ReadRunEntry(kRunValue, existing, _countof(existing)) ||
           ReadRunEntry(kLegacyRunValue, existing, _countof(existing));
}

static bool EnsureRunEntry(DWORD backgroundMode)
{
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;

    const wchar_t* suffix = backgroundMode == kModeFull ? L"--background" : L"--startup";
    wchar_t quoted[MAX_PATH + 40];
    if (swprintf_s(quoted, L"\"%s\" %s", exe, suffix) < 0) return false;

    wchar_t existing[MAX_PATH + 32] = {};
    if (ReadRunEntry(kRunValue, existing, _countof(existing)) && wcscmp(existing, quoted) == 0)
    {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kLegacyRunValue);
        return true;                      // already correct, leave the registry alone
    }

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr,
                        &key, nullptr) != ERROR_SUCCESS)
        return false;
    const LONG rc = RegSetValueExW(key, kRunValue, 0, REG_SZ, (const BYTE*)quoted,
                                   (DWORD)((wcslen(quoted) + 1) * sizeof(wchar_t)));
    RegCloseKey(key);
    if (rc != ERROR_SUCCESS) return false;

    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kLegacyRunValue);   // old name, same job
    return true;
}

static bool RemoveRunEntry()
{
    const LONG rc = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kLegacyRunValue);
    return rc == ERROR_SUCCESS || rc == ERROR_FILE_NOT_FOUND;
}

// --- full mode: notification-area app -----------------------------------------------------------
static HICON g_trayIcon = nullptr;
static bool g_trayAdded = false;
static Config g_bgCfg;

static void TrayAdd(HWND hwnd)
{
    if (g_trayAdded)
    {
        NOTIFYICONDATAW del = {};
        del.cbSize = sizeof(del);
        del.hWnd = hwnd;
        del.uID = kTrayId;
        Shell_NotifyIconW(NIM_DELETE, &del);
        g_trayAdded = false;
    }

    if (!g_trayIcon) g_trayIcon = LoadIconW(nullptr, IDI_APPLICATION);

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = kTrayCallback;
    nid.hIcon = g_trayIcon;
    wcscpy_s(nid.szTip, L"TaskbarLite - full mode");
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
    if (!g_trayAdded) Log("[bg] tray icon could not be added (%lu)", GetLastError());
}

static void TrayUpdate(HWND hwnd, const Config& cfg)
{
    if (!g_trayAdded) return;

    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    nid.uFlags = NIF_TIP;
    wcscpy_s(nid.szTip, cfg.backgroundMode == kModeFull
                           ? L"TaskbarLite - full mode"
                           : L"TaskbarLite - lite mode");
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

static void TrayRemove(HWND hwnd)
{
    if (!g_trayAdded) return;
    NOTIFYICONDATAW nid = {};
    nid.cbSize = sizeof(nid);
    nid.hWnd = hwnd;
    nid.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_trayAdded = false;
}

// Set when TaskbarLiteSetup.exe is present but would not start, so the caller can say why.
static bool g_setupAppBroken = false;

// TaskbarLiteSetup.exe signals this once its window is up (see MainWindow.xaml.cpp).
static const wchar_t* kSetupReadyEventName = L"Local\\TaskbarLiteSetupReady";

// The WinUI setup app, when it ships next to this exe. It is started as a child process and
// watched until it either has a live message loop or has died: on a machine that lacks one of its
// dependencies (the VC++ runtime, the Windows App Runtime) it dies before showing anything, and
// the caller falls back to the built-in dialog instead of leaving the user with no menu at all.
static bool LaunchSetupApp()
{
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;

    wchar_t* slash = wcsrchr(exe, L'\\');
    if (!slash) return false;
    slash[1] = 0;
    if (wcscat_s(exe, MAX_PATH, L"TaskbarLiteSetup.exe") != 0) return false;
    if (GetFileAttributesW(exe) == INVALID_FILE_ATTRIBUTES) return false;

    wchar_t cmd[MAX_PATH + 8];
    if (swprintf_s(cmd, L"\"%s\"", exe) < 0) return false;

    const HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, kSetupReadyEventName);
    if (ready) ResetEvent(ready);

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi))
    {
        Log("menu: could not start TaskbarLiteSetup.exe (%lu)", GetLastError());
        if (ready) CloseHandle(ready);
        g_setupAppBroken = true;
        return false;
    }
    CloseHandle(pi.hThread);

    // Success is the setup app signalling that its window is up. A dead process is a missing DLL
    // or a crash; a live one that never signals is the loader's own error box over a failed start.
    bool shown = false;
    if (ready)
    {
        shown = WaitForSingleObject(ready, 15000) == WAIT_OBJECT_0;
        CloseHandle(ready);
    }
    else
    {
        shown = WaitForInputIdle(pi.hProcess, 15000) == 0;
    }

    if (!shown)
    {
        DWORD code = 0;
        if (!GetExitCodeProcess(pi.hProcess, &code)) code = 0;
        Log("menu: TaskbarLiteSetup.exe never showed its window (0x%08lX)%s", code,
            code == 0xC0000135L ? " - a required DLL is missing" : "");
        g_setupAppBroken = true;
    }

    CloseHandle(pi.hProcess);
    return shown;
}

static void OpenSetup()
{
    if (LaunchSetupApp()) return;

    wchar_t exe[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, exe, MAX_PATH)) return;
    // --builtin: the setup app already failed here, so do not wait for it a second time.
    ShellExecuteW(nullptr, L"open", exe, L"--setup --builtin", nullptr, SW_SHOWNORMAL);
}

static bool StartBackgroundProcess()
{
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH) return false;

    wchar_t cmdline[MAX_PATH + 32];
    if (swprintf_s(cmdline, L"\"%s\" --background", exe) < 0) return false;

    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessW(exe, cmdline, nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi))
    {
        Log("[bg] could not start the tray app (%lu)", GetLastError());
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

static bool StopBackgroundInstance()
{
    HWND hwnd = FindWindowW(kBackgroundClass, nullptr);
    if (!hwnd) return false;

    PostMessageW(hwnd, WM_CLOSE, 0, 0);
    for (int i = 0; i < 30; i++)
    {
        if (!IsWindow(hwnd)) return true;
        Sleep(100);
    }
    return !IsWindow(hwnd);
}

enum
{
    IDM_OPEN_SETUP = 1,
    IDM_APPLY,
    IDM_LITE,
    IDM_FULL,
    IDM_EXIT
};

static void TrayMenu(HWND hwnd)
{
    POINT pt = {};
    GetCursorPos(&pt);

    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, IDM_OPEN_SETUP, L"Open setup");
    AppendMenuW(menu, MF_STRING, IDM_APPLY, L"Apply now");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (g_bgCfg.backgroundMode == kModeLite ? MF_CHECKED : 0),
                IDM_LITE, L"Lite mode (apply and exit)");
    AppendMenuW(menu, MF_STRING | (g_bgCfg.backgroundMode == kModeFull ? MF_CHECKED : 0),
                IDM_FULL, L"Full mode (stay in tray)");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_EXIT, L"Exit for now");

    SetForegroundWindow(hwnd);
    const int cmd = (int)TrackPopupMenu(menu,
                                        TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
                                        pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd)
    {
    case IDM_OPEN_SETUP:
        OpenSetup();
        break;

    case IDM_APPLY:
        g_bgCfg = ReadConfig();
        if (!ApplyLook(g_bgCfg, false)) SetTimer(hwnd, kRetryTimer, 3000, nullptr);
        TrayUpdate(hwnd, g_bgCfg);
        break;

    case IDM_LITE:
        g_bgCfg.backgroundMode = kModeLite;
        WriteConfig(g_bgCfg);
        if (HasRunEntry()) EnsureRunEntry(kModeLite);
        Log("[bg] switched to lite mode");
        DestroyWindow(hwnd);
        break;

    case IDM_FULL:
        g_bgCfg.backgroundMode = kModeFull;
        WriteConfig(g_bgCfg);
        if (HasRunEntry()) EnsureRunEntry(kModeFull);
        if (!ApplyLook(g_bgCfg, false)) SetTimer(hwnd, kRetryTimer, 3000, nullptr);
        TrayUpdate(hwnd, g_bgCfg);
        break;

    case IDM_EXIT:
        DestroyWindow(hwnd);
        break;
    }
}

static LRESULT CALLBACK BackgroundProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg)
    {
    case WM_CREATE:
        TrayAdd(hwnd);
        if (!g_trayAdded) SetTimer(hwnd, kTrayTimer, 1000, nullptr);
        return 0;

    case WM_TIMER:
        if (wp == kRetryTimer)
        {
            if (ApplyLook(g_bgCfg, false)) KillTimer(hwnd, kRetryTimer);
            return 0;
        }
        if (wp == kTrayTimer)
        {
            TrayAdd(hwnd);
            if (g_trayAdded) KillTimer(hwnd, kTrayTimer);
            return 0;
        }
        break;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, kRetryTimer);
        KillTimer(hwnd, kTrayTimer);
        TrayRemove(hwnd);
        PostQuitMessage(0);
        return 0;

    default:
        if (g_taskbarCreated && msg == g_taskbarCreated)
        {
            Log("[bg] Explorer restarted - re-applying");
            TrayAdd(hwnd);
            if (!g_trayAdded) SetTimer(hwnd, kTrayTimer, 1000, nullptr);

            g_bgCfg = ReadConfig();
            if (g_bgCfg.backgroundMode != kModeFull)
            {
                Log("[bg] mode is now lite - exiting");
                DestroyWindow(hwnd);
                return 0;
            }
            // Applied from the retry timer, so the tray keeps answering while the new taskbar's
            // XAML comes up; the timer stops itself once the TAP attaches.
            SetTimer(hwnd, kRetryTimer, 1500, nullptr);
            TrayUpdate(hwnd, g_bgCfg);
            return 0;
        }
        break;
    }

    if (msg == kTrayCallback)
    {
        switch (LOWORD(lp))
        {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            OpenSetup();
            return 0;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            TrayMenu(hwnd);
            return 0;
        }
        return 0;
    }

    if (msg == kTrayReload)
    {
        g_bgCfg = ReadConfig();
        if (g_bgCfg.backgroundMode != kModeFull)
        {
            Log("[bg] mode changed to lite - exiting");
            DestroyWindow(hwnd);
            return 0;
        }
        if (!ApplyLook(g_bgCfg, false)) SetTimer(hwnd, kRetryTimer, 3000, nullptr);
        TrayUpdate(hwnd, g_bgCfg);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int RunBackground(HINSTANCE inst)
{
    HANDLE mutex = CreateMutexW(nullptr, TRUE, kBackgroundMutex);
    if (!mutex)
    {
        Log("[bg] CreateMutex failed (%lu)", GetLastError());
        return 1;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        // Another tray app is already running: ask it to reload the registry settings.
        HWND existing = nullptr;
        for (int i = 0; i < 20 && !existing; i++)
        {
            existing = FindWindowW(kBackgroundClass, nullptr);
            if (!existing) Sleep(100);
        }
        if (existing) PostMessageW(existing, kTrayReload, 0, 0);
        else Log("[bg] another instance owns the mutex but no window was found");
        CloseHandle(mutex);
        return 0;
    }

    g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = BackgroundProc;
    wc.hInstance = inst;
    wc.lpszClassName = kBackgroundClass;
    wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (!RegisterClassExW(&wc))
    {
        Log("[bg] RegisterClassEx failed (%lu)", GetLastError());
        CloseHandle(mutex);
        return 1;
    }

    // A hidden top-level window (not message-only) so it receives the TaskbarCreated broadcast.
    HWND hwnd = CreateWindowExW(0, kBackgroundClass, L"TaskbarLite", WS_POPUP,
                                0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    if (!hwnd)
    {
        Log("[bg] CreateWindowEx failed (%lu)", GetLastError());
        CloseHandle(mutex);
        return 1;
    }

    g_bgCfg = ReadConfig();
    if (g_bgCfg.backgroundMode != kModeFull)
    {
        // Someone (setup, a shortcut) started the tray app while lite mode is selected: do not
        // override the user's choice, just go away again.
        Log("[bg] mode is lite - not starting");
        DestroyWindow(hwnd);
        ReleaseMutex(mutex);
        CloseHandle(mutex);
        return 0;
    }
    if (HasRunEntry()) EnsureRunEntry(kModeFull);

    Log("[bg] started (pid %lu)", GetCurrentProcessId());
    if (!ApplyLook(g_bgCfg, true)) SetTimer(hwnd, kRetryTimer, 3000, nullptr);
    TrayUpdate(hwnd, g_bgCfg);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}

// --- user feedback ------------------------------------------------------------------------------
// Started from a .bat/.cmd we print into that console; started by Windows at login (or by a
// double-click on the exe) there is no console, so we use a message box. Never both.
static bool g_console = false;

static void SetupFeedback(void)
{
    if (!AttachConsole(ATTACH_PARENT_PROCESS)) return;
    FILE* f = nullptr;
    if (freopen_s(&f, "CONOUT$", "w", stdout) != 0 || !f) return;
    freopen_s(&f, "CONOUT$", "w", stderr);
    g_console = true;
}

static void Feedback(const wchar_t* text, bool warning)
{
    if (g_console)
    {
        wprintf(L"%ls\n", text);
        fflush(stdout);
        return;
    }
    MessageBoxW(nullptr, text, L"TaskbarLite", MB_OK | (warning ? MB_ICONWARNING : MB_ICONINFORMATION));
}

static void ClearLog(void)
{
    wchar_t path[MAX_PATH];
    if (!GetTempPathW(MAX_PATH, path)) return;
    if (wcscat_s(path, MAX_PATH, L"TaskbarLite.log") != 0) return;
    DeleteFileW(path);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR cmdLine, int)
{
    const bool uninstall = HasArg(cmdLine, L"--uninstall");
    const bool setupWanted = HasArg(cmdLine, L"--setup");
    const bool confirm = HasArg(cmdLine, L"--install");
    const bool startupRun = HasArg(cmdLine, L"--startup");
    const bool background = HasArg(cmdLine, L"--background");
    const bool stopBackground = HasArg(cmdLine, L"--stop-background");
    const bool picod = HasArg(cmdLine, L"--picod");

    if (uninstall || confirm || setupWanted || stopBackground) SetupFeedback();

    if (stopBackground)
    {
        const bool wasRunning = FindWindowW(kBackgroundClass, nullptr) != nullptr;
        StopBackgroundInstance();
        Log("---- stop background: %s", wasRunning ? "stopped" : "not running");
        Feedback(wasRunning ? L"TaskbarLite tray app stopped."
                            : L"TaskbarLite is not running in the tray.",
                 false);
        return 0;
    }

    if (background)
    {
        Log("---- background start (pid %lu)", GetCurrentProcessId());
        return RunBackground(inst);
    }

    if (uninstall)
    {
        const bool stopped = StopBackgroundInstance();
        const bool ok = RemoveRunEntry();
        Log("---- uninstall: %s%s", ok ? "login entry removed" : "could not remove login entry",
            stopped ? ", tray app stopped" : "");
        Feedback(ok ? L"Startup entry removed and the tray app stopped.\r\n"
                      L"TaskbarLite no longer starts with Windows.\r\n"
                      L"The current taskbar look stays until Explorer restarts."
                    : L"Could not remove the startup entry.",
                 !ok);
        return ok ? 0 : 1;
    }

    ClearLog();
    Log("---- start (pid %lu)", GetCurrentProcessId());

    // --- settings, command line overrides ------------------------------------------------
    Config cfg = ReadConfig();
    bool dirty = false;
    bool anyCli = false;

    const int cliMode = ParseModeArg(cmdLine, &cfg.backgroundMode);
    if (cliMode < 0) Log("ignoring --mode: use lite or full");
    else if (cliMode > 0) anyCli = dirty = true;

    const int cliPreview = ParsePreviewArg(cmdLine, &cfg.previewMode, &cfg.previewColor);
    if (cliPreview < 0) Log("ignoring --preview: use clear, default or a 6-digit hex colour");
    else if (cliPreview > 0) anyCli = dirty = true;

    wchar_t token[32];
    if (ValueAfter(cmdLine, L"--preview-opacity", token, _countof(token)))
    {
        wchar_t* end = nullptr;
        const unsigned long v = wcstoul(token, &end, 10);
        if (end && !*end && v <= 100) { cfg.previewOpacity = (DWORD)v; anyCli = dirty = true; }
        else Log("ignoring --preview-opacity: use 0-100");
    }

    if (ValueAfter(cmdLine, L"--taskbar", token, _countof(token)))
    {
        if (_wcsicmp(token, L"clear") == 0)
        {
            cfg.taskbarOpacity = 0;
            anyCli = dirty = true;
        }
        else if (ParseHex(token, &cfg.taskbarColor))
        {
            if (cfg.taskbarOpacity == 0) cfg.taskbarOpacity = 60;
            anyCli = dirty = true;
        }
        else Log("ignoring --taskbar: use clear or a 6-digit hex colour");
    }

    if (ValueAfter(cmdLine, L"--opacity", token, _countof(token)))
    {
        wchar_t* end = nullptr;
        const unsigned long v = wcstoul(token, &end, 10);
        if (end && !*end && v <= 100) { cfg.taskbarOpacity = (DWORD)v; anyCli = dirty = true; }
        else Log("ignoring --opacity: use 0-100");
    }

    if (ValueAfter(cmdLine, L"--separator", token, _countof(token)))
    {
        // --separator on keeps the line, off removes it (which is also the default).
        if (_wcsicmp(token, L"on") == 0) { cfg.removeSeparator = false; anyCli = dirty = true; }
        else if (_wcsicmp(token, L"off") == 0) { cfg.removeSeparator = true; anyCli = dirty = true; }
        else Log("ignoring --separator: use on or off");
    }

    if (ValueAfter(cmdLine, L"--menu", token, _countof(token)))
    {
        if (_wcsicmp(token, L"default") == 0) { cfg.menuMode = 0; anyCli = dirty = true; }
        else if (ParseHex(token, &cfg.menuColor)) { cfg.menuMode = 1; anyCli = dirty = true; }
        else Log("ignoring --menu: use default or a 6-digit hex colour");
    }

    if (ValueAfter(cmdLine, L"--menu-opacity", token, _countof(token)))
    {
        wchar_t* end = nullptr;
        const unsigned long v = wcstoul(token, &end, 10);
        if (end && !*end && v <= 100) { cfg.menuOpacity = (DWORD)v; anyCli = dirty = true; }
        else Log("ignoring --menu-opacity: use 0-100");
    }

    // --- menu: the WinUI app if installed, else the built-in dialog ----------------------
    // A plain double-click is someone looking for the settings, so it opens setup every time;
    // scripts and the login entry pass a flag and only apply.
    const bool firstRun = !startupRun && !confirm && !anyCli && !HasArg(cmdLine, L"--apply");
    g_startup = HasRunEntry() || !cfg.exists;      // reflect what is really registered

    if (setupWanted || firstRun)
    {
        if (!HasArg(cmdLine, L"--builtin") && LaunchSetupApp())
        {
            Log("menu: handed over to TaskbarLiteSetup.exe");
            return 0;
        }

        if (g_setupAppBroken)
            MessageBoxW(nullptr,
                        L"The TaskbarLite setup window (TaskbarLiteSetup.exe) could not start.\r\n"
                        L"Usually one of its bundled libraries is missing, or the download was not\r\n"
                        L"extracted as a whole - keep every file from the zip in one folder.\r\n\r\n"
                        L"The basic setup window opens instead; it offers the same settings.\r\n"
                        L"Details are written to %TEMP%\\TaskbarLite.log.",
                        L"TaskbarLite", MB_OK | MB_ICONWARNING);

        g_cfg = cfg;
        if (!ShowSetup(inst))
        {
            Log("setup: cancelled");
            return 0;
        }
        cfg = g_cfg;
        dirty = true;
        Log("setup: taskbar %lu%% #%06X, separator %s, preview %lu #%06X %lu%%, mode %s",
            (unsigned)cfg.taskbarOpacity, (unsigned)cfg.taskbarColor,
            cfg.removeSeparator ? "removed" : "kept", (unsigned)cfg.previewMode,
            (unsigned)cfg.previewColor, (unsigned)cfg.previewOpacity, DescribeMode(cfg.backgroundMode));
    }

    if (dirty) Log("settings %s", WriteConfig(cfg) ? "stored" : "NOT stored");

    if (picod) cfg.backgroundMode = kModeLite;   // in memory only: the saved run mode stays for standalone use
    const bool startup = picod || (g_startup ? EnsureRunEntry(cfg.backgroundMode) : RemoveRunEntry());
    Log("login entry: %s", g_startup ? (startup ? "ok" : "could not write it")
                                     : (startup ? "removed" : "could not remove"));

    bool applied = false;
    bool trayStarted = false;

    if (cfg.backgroundMode == kModeFull)
    {
        // The resident app applies the look (or asks an existing instance to reload).
        trayStarted = StartBackgroundProcess();
        if (!trayStarted) applied = ApplyLook(cfg, true);
        Log("mode: full, tray app %s", trayStarted ? "started" : "could not start");
    }
    else
    {
        StopBackgroundInstance();
        applied = ApplyLook(cfg, true);
        Log("mode: lite, apply %s", applied ? "ok" : "failed");
    }

    const bool ok = cfg.backgroundMode == kModeFull ? (trayStarted || applied) : applied;

    if (confirm)
    {
        wchar_t taskbar[64], preview[80], msg[800];
        DescribeTaskbar(cfg, taskbar, _countof(taskbar));
        DescribePreview(cfg, preview, _countof(preview));

        const wchar_t* intro = !(ok && startup)
            ? L"Applied, but something failed - see \r\n%TEMP%\\TaskbarLite.log\r\n\r\n"
            : cfg.backgroundMode == kModeFull
                ? L"Applied, and enabled at startup.\r\n"
                  L"Full mode keeps a small icon in the notification area so the look comes back\r\n"
                  L"automatically after Explorer restarts. Right-click it to open setup or exit.\r\n\r\n"
                : L"Applied, and enabled at startup.\r\n"
                  L"TaskbarLite runs once at every login, applies the look and exits -\r\n"
                  L"no extra process stays in the background.\r\n\r\n";

        _snwprintf_s(msg, _countof(msg), _TRUNCATE, L"%ls%ls%ls%ls%ls%ls%ls",
                     intro,
                     L"Run mode: ", DescribeMode(cfg.backgroundMode), L"\r\n",
                     L"Taskbar background: ", taskbar, L"\r\nHover preview: ", preview);
        Feedback(msg, !(ok && startup));
    }

    return ok ? 0 : 3;
}