#include "hotkey.h"

// Marks key events NeonSnip injects itself, so the hook lets them through untouched.
static const ULONG_PTR kInjectTag = 0x5049434F;   // "NEONTOOLS"
// Unassigned virtual key. Pressing it between Win down and Win up stops Windows from
// treating the Win release as a lone tap (which opens Start), and the same for Alt (menu bar).
static const WORD kDummyVk = 0xE8;

static HHOOK g_hook;
static HWND g_target;
static bool g_registered;
static UINT g_mods, g_vk;

static bool g_swallowing;   // the trigger key went down inside the combo; swallow until it goes up
static bool g_comboUsed;    // inject the dummy key before Win or Alt goes up

static bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// Asked from Windows at each press. A state tracked from the hook's own events goes wrong when a key goes up on
// the lock screen (Win+L), which the hook never sees: Win then counted as held.
static UINT CurrentMods()
{
    UINT m = 0;
    if (KeyDown(VK_LWIN) || KeyDown(VK_RWIN)) m |= MOD_WIN;
    if (KeyDown(VK_SHIFT)) m |= MOD_SHIFT;
    if (KeyDown(VK_CONTROL)) m |= MOD_CONTROL;
    if (KeyDown(VK_MENU)) m |= MOD_ALT;
    return m;
}

static void SendDummyKey()
{
    INPUT in[2] = {};
    for (int i = 0; i < 2; i++) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = kDummyVk;
        in[i].ki.dwFlags = i ? KEYEVENTF_KEYUP : 0;
        in[i].ki.dwExtraInfo = kInjectTag;
    }
    SendInput(2, in, sizeof(INPUT));
}

// Runs on every key event in the session. It only compares and posts: no allocation,
// no I/O, no waiting. Windows drops a hook that is slower than LowLevelHooksTimeout.
static LRESULT CALLBACK HookProc(int code, WPARAM wp, LPARAM lp)
{
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wp, lp);
    const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
    if (k->dwExtraInfo == kInjectTag) return CallNextHookEx(g_hook, code, wp, lp);

    bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    DWORD vk = k->vkCode;
    switch (vk) {
    case VK_LWIN: case VK_RWIN: case VK_LMENU: case VK_RMENU:
        if (!down && g_comboUsed) {
            SendDummyKey();
            g_comboUsed = KeyDown(vk == VK_LWIN ? VK_RWIN : vk == VK_RWIN ? VK_LWIN : vk == VK_LMENU ? VK_RMENU : VK_LMENU);
        }
        break;
    default:
        if (vk == g_vk) {
            if (down && CurrentMods() == g_mods) {
                if (!g_swallowing) PostMessageW(g_target, WM_NEONSNIP_TRIGGER, 0, 0);   // auto-repeat posts once
                g_swallowing = true;
                g_comboUsed = (g_mods & (MOD_WIN | MOD_ALT)) != 0;
                return 1;
            }
            if (!down && g_swallowing) {
                g_swallowing = false;
                return 1;
            }
        }
        break;
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}

HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error)
{
    HotkeyDisarm(hwnd);
    *win32Error = 0;
    g_target = hwnd;
    g_mods = spec->mods;
    g_vk = spec->vk;
    if (takeover) {
        g_swallowing = g_comboUsed = false;
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
        if (!g_hook) { *win32Error = GetLastError(); return ARM_HOOK_FAILED; }
        return ARM_OK;
    }
    if (!RegisterHotKey(hwnd, NEONSNIP_HOTKEY_ID, spec->mods | MOD_NOREPEAT, spec->vk)) {
        *win32Error = GetLastError();
        return ARM_TAKEN;
    }
    g_registered = true;
    return ARM_OK;
}

void HotkeyDisarm(HWND hwnd)
{
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_registered) { UnregisterHotKey(hwnd, NEONSNIP_HOTKEY_ID); g_registered = false; }
}

bool HotkeyIsHooked() { return g_hook != nullptr; }
