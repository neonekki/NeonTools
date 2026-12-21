// NeonBar settings in %APPDATA%\NeonBar\settings.ini, shared by TaskbarLite.exe and
// TaskbarLiteTap.dll. Values keep their old registry names in code; this table maps each one to
// its INI key, so both sides read and write the same file.
#pragma once
#include "ini_values.h"

struct IniDword { const wchar_t* name; const wchar_t* section; const wchar_t* key; const wchar_t* const* choices; int count; bool color, flag; };

static const wchar_t* const kPreviewModes[] = { L"clear", L"windows", L"color" };
static const wchar_t* const kMenuModes[] = { L"windows", L"color" };
static const wchar_t* const kRunModes[] = { L"lite", L"full" };

static const IniDword kIniDwords[] = {
    { L"TaskbarColor",    L"taskbar", L"color",            nullptr,       0, true,  false },
    { L"TaskbarOpacity",  L"taskbar", L"opacity",          nullptr,       0, false, false },
    { L"RemoveSeparator", L"taskbar", L"remove_separator", nullptr,       0, false, true  },
    { L"PreviewMode",     L"preview", L"mode",             kPreviewModes, 3, false, false },
    { L"PreviewColor",    L"preview", L"color",            nullptr,       0, true,  false },
    { L"PreviewOpacity",  L"preview", L"opacity",          nullptr,       0, false, false },
    { L"MenuMode",        L"menus",   L"mode",             kMenuModes,    2, false, false },
    { L"MenuColor",       L"menus",   L"color",            nullptr,       0, true,  false },
    { L"MenuOpacity",     L"menus",   L"opacity",          nullptr,       0, false, false },
    { L"BackgroundMode",  L"general", L"run_mode",         kRunModes,     2, false, false },
};

static const wchar_t kIniTemplate[] =
    L"; NeonBar settings\r\n"
    L"; Every key is optional. A missing or invalid value falls back to the default.\r\n"
    L"; Colors are #RRGGBB, opacity is 0 to 100 (taskbar opacity 0 = fully clear).\r\n"
    L"; preview mode: clear|windows|color. menus mode: windows|color. run_mode: lite|full.\r\n"
    L"\r\n[meta]\r\nschema_version=1\r\n";

static const IniDword* FindIniDword(const wchar_t* name)
{
    for (const IniDword& e : kIniDwords)
        if (!lstrcmpW(e.name, name)) return &e;
    return nullptr;
}

static bool IniReadDword(const IniDoc* d, const wchar_t* name, DWORD* out)
{
    const IniDword* e = FindIniDword(name);
    if (!e) return false;
    int i = 0;
    unsigned c = 0;
    bool b = false;
    if (e->color) { if (!IniGetColor(d, e->section, e->key, &c)) return false; *out = c; return true; }
    if (e->flag) { if (!IniGetBool(d, e->section, e->key, &b)) return false; *out = b; return true; }
    if (e->choices) { if (!IniGetChoice(d, e->section, e->key, e->choices, e->count, &i)) return false; *out = (DWORD)i; return true; }
    if (!IniGetInt(d, e->section, e->key, 0, 100, &i)) return false;
    *out = (DWORD)i;
    return true;
}

static bool IniWriteDword(IniDoc* d, const wchar_t* name, DWORD v)
{
    const IniDword* e = FindIniDword(name);
    if (!e) return false;
    if (e->color) return IniSetColor(d, e->section, e->key, v);
    if (e->flag) return IniSetBool(d, e->section, e->key, v != 0);
    if (e->choices) return v < (DWORD)e->count && IniSet(d, e->section, e->key, e->choices[v]);
    return IniSetInt(d, e->section, e->key, (int)v);
}

// Folder and file. Expanded from %APPDATA%, which ShellExperienceHost (an AppContainer) also has.
static bool SettingsFolder(wchar_t* out, DWORD cch)
{
    DWORD n = ExpandEnvironmentStringsW(L"%APPDATA%\\NeonBar", out, cch);
    return n && n <= cch && out[0] != L'%';
}

static bool SettingsFile(wchar_t* out, DWORD cch)
{
    return SettingsFolder(out, cch) && wcscat_s(out, cch, L"\\settings.ini") == 0;
}
