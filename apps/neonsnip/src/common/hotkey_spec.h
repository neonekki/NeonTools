// Hotkey strings such as "Win+Shift+S" <-> RegisterHotKey modifiers and virtual key.
#pragma once
#include <windows.h>

struct HotkeySpec {
    UINT mods;   // MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_SHIFT, without MOD_NOREPEAT
    UINT vk;
};

// Parses "Win+Shift+S", case-insensitive, spaces allowed around '+'.
// Modifiers: Win, Ctrl (Control), Alt, Shift. Exactly one key: A-Z, 0-9, F1-F24, PrintScreen
// (PrtSc), Pause, Insert, Delete, Home, End, PageUp, PageDown, Space.
// Rejects combos that would break typing: a letter, digit or Space needs Win, Ctrl or Alt.
bool ParseHotkey(const wchar_t* text, HotkeySpec* out);

// Writes the canonical form, for example "Win+Shift+S". Returns false if cch is too small.
bool FormatHotkey(const HotkeySpec* spec, wchar_t* out, int cch);

// True for Win+Shift+S, the one combo NeonSnip takes over from Windows with a keyboard hook.
bool IsWindowsSnipHotkey(const HotkeySpec* spec);
