#include "daemon/hotkey.h"

// Marks key events PicoShot injects itself, so the hook lets them through untouched.
static const ULONG_PTR kInjectTag = 0x53594E53;   // "SYNS"
// Unassigned virtual key. Pressing it between Win down and Win up stops Windows from
// treating the Win release as a lone tap (which opens Start), and the same for Alt (menu bar).
static const WORD kDummyVk = 0xE8;

static HHOOK g_hook;
static HWND g_target;
static bool g_registered;
static UINT g_mods, g_vk;

// Key state seen by the hook. Left and right are tracked apart so releasing one Shift
// while the other is held keeps Shift down.
static bool g_lwin, g_rwin, g_lshift, g_rshift, g_lctrl, g_rctrl, g_lalt, g_ralt;
static bool g_swallowing;   // the trigger key went down inside the combo; swallow until it goes up
static bool g_comboUsed;    // inject the dummy key before Win or Alt goes up

static UINT CurrentMods()
{
    UINT m = 0;
    if (g_lwin || g_rwin) m |= MOD_WIN;
    if (g_lshift || g_rshift) m |= MOD_SHIFT;
    if (g_lctrl || g_rctrl) m |= MOD_CONTROL;
    if (g_lalt || g_ralt) m |= MOD_ALT;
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
            bool otherHeld = (vk == VK_LWIN ? g_rwin : vk == VK_RWIN ? g_lwin : false)
                          || (vk == VK_LMENU ? g_ralt : vk == VK_RMENU ? g_lalt : false);
            if (!otherHeld) g_comboUsed = false;
        }
        if (vk == VK_LWIN) g_lwin = down;
        else if (vk == VK_RWIN) g_rwin = down;
        else if (vk == VK_LMENU) g_lalt = down;
        else g_ralt = down;
        break;
    case VK_LSHIFT: g_lshift = down; break;
    case VK_RSHIFT: g_rshift = down; break;
    case VK_LCONTROL: g_lctrl = down; break;
    case VK_RCONTROL: g_rctrl = down; break;
    default:
        if (vk == g_vk) {
            if (down && CurrentMods() == g_mods) {
                if (!g_swallowing) PostMessageW(g_target, WM_PICOSHOT_TRIGGER, 0, 0);   // auto-repeat posts once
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

static bool KeyDown(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

HotkeyArmResult HotkeyArm(HWND hwnd, const HotkeySpec* spec, bool takeover, DWORD* win32Error)
{
    HotkeyDisarm(hwnd);
    *win32Error = 0;
    g_target = hwnd;
    g_mods = spec->mods;
    g_vk = spec->vk;
    if (takeover) {
        g_lwin = KeyDown(VK_LWIN); g_rwin = KeyDown(VK_RWIN);
        g_lshift = KeyDown(VK_LSHIFT); g_rshift = KeyDown(VK_RSHIFT);
        g_lctrl = KeyDown(VK_LCONTROL); g_rctrl = KeyDown(VK_RCONTROL);
        g_lalt = KeyDown(VK_LMENU); g_ralt = KeyDown(VK_RMENU);
        g_swallowing = g_comboUsed = false;
        g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
        if (!g_hook) { *win32Error = GetLastError(); return ARM_HOOK_FAILED; }
        return ARM_OK;
    }
    if (!RegisterHotKey(hwnd, PICOSHOT_HOTKEY_ID, spec->mods | MOD_NOREPEAT, spec->vk)) {
        *win32Error = GetLastError();
        return ARM_TAKEN;
    }
    g_registered = true;
    return ARM_OK;
}

void HotkeyDisarm(HWND hwnd)
{
    if (g_hook) { UnhookWindowsHookEx(g_hook); g_hook = nullptr; }
    if (g_registered) { UnregisterHotKey(hwnd, PICOSHOT_HOTKEY_ID); g_registered = false; }
}

bool HotkeyIsHooked() { return g_hook != nullptr; }
