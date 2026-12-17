// Arms the capture hotkey in one of two ways (PLAN.md section 8):
//   - takeover: a WH_KEYBOARD_LL hook that swallows the combo before Windows sees it.
//     Used for Win+Shift+S, which Explorer registers for its own snip.
//   - RegisterHotKey for every other combo.
// Both deliver to the daemon window: WM_PICOSHOT_TRIGGER from the hook, WM_HOTKEY (id 1) otherwise.
#pragma once
#include <windows.h>
#include "common/hotkey_spec.h"

#define WM_PICOSHOT_TRIGGER (WM_APP + 2)
#define PICOSHOT_HOTKEY_ID 1

enum HotkeyArmResult {
    ARM_OK,
    ARM_TAKEN,         // RegisterHotKey: ERROR_HOTKEY_ALREADY_REGISTERED or another failure
    ARM_HOOK_FAILED,   // SetWindowsHookExW failed
};

HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error);
void HotkeyDisarm(HWND hwnd);
bool HotkeyIsHooked();
