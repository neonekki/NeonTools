// Notification-area icon, balloon messages and the on-demand tray menu.
#pragma once
#include <windows.h>

#define WM_PICOSHOT_TRAY (WM_APP + 1)

enum TrayState { TRAY_OK, TRAY_DISABLED, TRAY_WARNING };

enum TrayCommand {
    IDM_ENABLED = 1001,
    IDM_OPEN_SETTINGS,
    IDM_OPEN_FOLDER,
    IDM_RESTART,
    IDM_QUIT,
    IDM_CHOOSE_FOLDER,
};

void TrayAdd(HWND hwnd);      // also called after Explorer restarts (TaskbarCreated)
void TrayRemove(HWND hwnd);
void TraySetState(HWND hwnd, TrayState state, const wchar_t* tooltip);

// Windows shows it as a toast. flags: NIIF_INFO, NIIF_WARNING or NIIF_ERROR.
void TrayBalloon(HWND hwnd, DWORD flags, const wchar_t* title, const wchar_t* text);

// Builds the menu, shows it at the cursor, destroys it (settings too). Returns the chosen
// command id or 0. settings: the Settings submenu, or null to leave it out.
// theme: [ui] theme (THEME_*); dark gives a dark menu on a black background.
int TrayShowMenu(HWND hwnd, bool enabled, const wchar_t* versionText, HMENU settings, int theme);
