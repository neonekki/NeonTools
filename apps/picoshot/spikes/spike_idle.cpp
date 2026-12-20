// Spike: idle footprint of a minimal resident process (PicoShotd model).
//
// Modes (first argument):
//   --bare     no window: only a GetMessage loop. Floor for a static-CRT GUI exe.
//   --window   hidden top-level window + RegisterHotKey, no tray icon.
//   (default)  hidden window + hotkey + tray icon + TaskbarCreated handling.
// Extra flag:
//   --winshifts  register Win+Shift+S. Default is Ctrl+Alt+Shift+F12 so it never collides.
//
// The process trims its working set once after setup, then blocks in GetMessage forever.
// Measure it from outside (see run_idle.ps1). Quit from the tray menu or by killing it.
#include <windows.h>
#include <shellapi.h>

static UINT g_taskbarCreated;
static NOTIFYICONDATAW g_nid;
static bool g_useTray = true;
static const UINT WM_TRAY = WM_APP + 1;
static const UINT ID_QUIT = 1;

static void AddTrayIcon(HWND hwnd)
{
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = hwnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_TRAY;
    g_nid.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    lstrcpynW(g_nid.szTip, L"PicoShot spike_idle", ARRAYSIZE(g_nid.szTip));
    Shell_NotifyIconW(NIM_ADD, &g_nid);
}

static void ShowTrayMenu(HWND hwnd)
{
    // Created on demand and destroyed right after, as PLAN.md 3.1 requires.
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, ID_QUIT, L"Quit spike");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, nullptr);
    DestroyMenu(menu);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g_taskbarCreated && g_useTray) {   // Explorer restarted: re-add the icon.
        AddTrayIcon(hwnd);
        return 0;
    }
    switch (msg) {
    case WM_HOTKEY:
        return 0;
    case WM_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_LBUTTONUP) ShowTrayMenu(hwnd);
        return 0;
    case WM_COMMAND:
        if (LOWORD(wp) == ID_QUIT) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (g_useTray) Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int)
{
    bool bare = wcsstr(cmd, L"--bare") != nullptr;
    bool windowOnly = wcsstr(cmd, L"--window") != nullptr;
    bool winShiftS = wcsstr(cmd, L"--winshifts") != nullptr;
    g_useTray = !bare && !windowOnly;

    if (!bare) {
        g_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        WNDCLASSW wc = {};
        wc.lpfnWndProc = WndProc;
        wc.hInstance = inst;
        wc.lpszClassName = L"PicoShotSpikeIdleWindow";
        RegisterClassW(&wc);
        // Hidden top-level (not HWND_MESSAGE) so it receives the TaskbarCreated broadcast.
        HWND hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                    0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
        UINT mods = MOD_NOREPEAT | (winShiftS ? (MOD_WIN | MOD_SHIFT) : (MOD_CONTROL | MOD_ALT | MOD_SHIFT));
        UINT vk = winShiftS ? 'S' : VK_F12;
        if (!RegisterHotKey(hwnd, 1, mods, vk)) {
            // Visible failure, never silent. Spike uses a message box only here.
            wchar_t buf[96];
            wsprintfW(buf, L"RegisterHotKey failed, error %lu", GetLastError());
            MessageBoxW(nullptr, buf, L"spike_idle", MB_OK | MB_ICONWARNING);
        }
        if (g_useTray) AddTrayIcon(hwnd);
    }

    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
