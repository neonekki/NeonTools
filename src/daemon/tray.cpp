#include "daemon/tray.h"
#include <shellapi.h>
#include "resource_ids.h"
#include "common/settings.h"

static const UINT kTrayId = 1;
static bool g_added;
static TrayState g_state = TRAY_OK;
static wchar_t g_tip[128] = L"PicoShot";

// The PicoShot icon, or the system warning icon while something needs the user's attention.
// LR_SHARED icons are owned by the system and never destroyed here.
static HICON IconFor(TrayState state)
{
    int cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON);
    if (state != TRAY_WARNING) {
        HICON icon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_APP), IMAGE_ICON, cx, cy,
                                       LR_SHARED);
        if (icon) return icon;
    }
    LPCWSTR id = state == TRAY_WARNING ? IDI_WARNING : IDI_APPLICATION;
    return (HICON)LoadImageW(nullptr, id, IMAGE_ICON, cx, cy, LR_SHARED);
}

static void Fill(NOTIFYICONDATAW* nid, HWND hwnd)
{
    ZeroMemory(nid, sizeof(*nid));
    nid->cbSize = sizeof(*nid);
    nid->hWnd = hwnd;
    nid->uID = kTrayId;
}

void TrayAdd(HWND hwnd)
{
    NOTIFYICONDATAW nid;
    Fill(&nid, hwnd);
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    nid.uCallbackMessage = WM_PICOSHOT_TRAY;
    nid.hIcon = IconFor(g_state);
    lstrcpynW(nid.szTip, g_tip, ARRAYSIZE(nid.szTip));
    g_added = Shell_NotifyIconW(NIM_ADD, &nid) != FALSE;
}

void TrayRemove(HWND hwnd)
{
    if (!g_added) return;
    NOTIFYICONDATAW nid;
    Fill(&nid, hwnd);
    Shell_NotifyIconW(NIM_DELETE, &nid);
    g_added = false;
}

void TraySetState(HWND hwnd, TrayState state, const wchar_t* tooltip)
{
    g_state = state;
    lstrcpynW(g_tip, tooltip, ARRAYSIZE(g_tip));
    if (!g_added) return;
    NOTIFYICONDATAW nid;
    Fill(&nid, hwnd);
    nid.uFlags = NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    nid.hIcon = IconFor(state);
    lstrcpynW(nid.szTip, g_tip, ARRAYSIZE(nid.szTip));
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

void TrayBalloon(HWND hwnd, DWORD flags, const wchar_t* title, const wchar_t* text)
{
    if (!g_added) return;
    NOTIFYICONDATAW nid;
    Fill(&nid, hwnd);
    nid.uFlags = NIF_INFO;
    nid.dwInfoFlags = flags;
    lstrcpynW(nid.szInfoTitle, title, ARRAYSIZE(nid.szInfoTitle));
    lstrcpynW(nid.szInfo, text, ARRAYSIZE(nid.szInfo));
    Shell_NotifyIconW(NIM_MODIFY, &nid);
}

// Windows app theme: AppsUseLightTheme 0 means dark. Missing means light.
static bool SystemUsesDark()
{
    DWORD v = 1, size = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size) != ERROR_SUCCESS)
        return false;
    return v == 0;
}

// Dark popup menus. Windows has no public API for them: uxtheme.dll exports
// SetPreferredAppMode (ordinal 135, Windows 10 1903 and later) and FlushMenuThemes (136),
// which programs such as Notepad++ use for the same purpose. If either is missing the menu
// stays light. PicoShot needs Windows 10 22H2, so ordinal 135 has this meaning there.
static void ApplyMenuTheme(HWND hwnd, bool dark)
{
    enum PreferredAppMode { APPMODE_DEFAULT, APPMODE_ALLOWDARK, APPMODE_FORCEDARK, APPMODE_FORCELIGHT };
    typedef int(WINAPI * SetModeFn)(int);
    typedef void(WINAPI * FlushFn)();
    typedef BOOL(WINAPI * AllowWindowFn)(HWND, BOOL);
    static HMODULE ux = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!ux) return;
    auto setMode = (SetModeFn)GetProcAddress(ux, MAKEINTRESOURCEA(135));
    auto flush = (FlushFn)GetProcAddress(ux, MAKEINTRESOURCEA(136));
    auto allowWindow = (AllowWindowFn)GetProcAddress(ux, MAKEINTRESOURCEA(133));
    if (!setMode || !flush) return;
    if (allowWindow) allowWindow(hwnd, dark);
    setMode(dark ? APPMODE_FORCEDARK : APPMODE_FORCELIGHT);
    flush();
}

int TrayShowMenu(HWND hwnd, bool enabled, const wchar_t* versionText, HMENU settings, int theme)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) {
        if (settings) DestroyMenu(settings);
        return 0;
    }
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, versionText);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (enabled ? MF_CHECKED : MF_UNCHECKED), IDM_ENABLED, L"&Enabled");
    if (settings) AppendMenuW(menu, MF_POPUP, (UINT_PTR)settings, L"&Settings");
    else AppendMenuW(menu, MF_STRING, IDM_OPEN_SETTINGS, L"Open &settings.ini");
    AppendMenuW(menu, MF_STRING, IDM_OPEN_FOLDER, L"Open save &folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_RESTART, L"&Restart");
    AppendMenuW(menu, MF_STRING, IDM_QUIT, L"&Quit");

    // [ui] theme: dark menus, with a jet black background like the capture bars.
    bool dark = theme == THEME_DARK || (theme == THEME_SYSTEM && SystemUsesDark());
    ApplyMenuTheme(hwnd, dark);
    HBRUSH black = dark ? CreateSolidBrush(RGB(0, 0, 0)) : nullptr;
    if (black) {
        MENUINFO mi = { sizeof(mi) };
        mi.fMask = MIM_BACKGROUND | MIM_APPLYTOSUBMENUS;
        mi.hbrBack = black;
        SetMenuInfo(menu, &mi);
    }
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);   // so the menu closes when the user clicks elsewhere
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (black) DeleteObject(black);
    return cmd;
}
