// Tray menu "Settings" submenu: every setting with a fixed set of values, as check marks
// and radio lists, so it can be changed without opening settings.ini. Settings that need
// free text (palette, font, file name pattern) stay in the file.
#pragma once
#include <windows.h>
#include "common/ini.h"

enum {
    IDM_SETTING_FIRST = 3000,     // IDM_SETTING_FIRST + entry * 16 + choice
    IDM_SETTING_LAST = 3999,
};

// Builds the submenu. Current values come from user, else from defaults. folderCmd and
// openCmd are the command ids for "Change save folder..." and "Open settings.ini".
HMENU SettingsMenuBuild(const IniDoc* user, const IniDoc* defaults, UINT openCmd, UINT folderCmd);

// For a command id from the submenu: the key to write and its new value. False for other ids.
bool SettingsMenuChoice(int id, const wchar_t** section, const wchar_t** key, const wchar_t** value);
