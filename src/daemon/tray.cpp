#include "daemon/tray.h"
#include <shellapi.h>

static const UINT kTrayId = 1;
static bool g_added;
static TrayState g_state = TRAY_OK;
static wchar_t g_tip[128] = L"PicoShot";

// Placeholder icons until the PicoShot .ico exists (PLAN.md section 15).
static HICON IconFor(TrayState state)
{
    LPCWSTR id = state == TRAY_WARNING ? IDI_WARNING : IDI_APPLICATION;
    int cx = GetSystemMetrics(SM_CXSMICON), cy = GetSystemMetrics(SM_CYSMICON);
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

int TrayShowMenu(HWND hwnd, bool enabled, const wchar_t* versionText)
{
    HMENU menu = CreatePopupMenu();
    if (!menu) return 0;
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, versionText);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (enabled ? MF_CHECKED : MF_UNCHECKED), IDM_ENABLED, L"&Enabled");
    AppendMenuW(menu, MF_STRING, IDM_OPEN_SETTINGS, L"Open &settings.ini");
    AppendMenuW(menu, MF_STRING, IDM_OPEN_FOLDER, L"Open save &folder");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, IDM_RESTART, L"&Restart");
    AppendMenuW(menu, MF_STRING, IDM_QUIT, L"&Quit");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);   // so the menu closes when the user clicks elsewhere
    int cmd = (int)TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
    return cmd;
}
