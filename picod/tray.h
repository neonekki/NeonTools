// Notification-area icon, balloon messages and the on-demand tray menu.
#pragma once
#include <windows.h>

#define WM_PICOSHOT_TRAY (WM_APP + 1)

enum TrayState { TRAY_OK, TRAY_DISABLED, TRAY_WARNING };

enum TrayCommand {
    IDM_ENABLED = 1001,       // PicoShot on or off
    IDM_OPEN_SETTINGS,        // PicoShot settings.ini
    IDM_OPEN_FOLDER,
    IDM_RESTART,
    IDM_QUIT,
    IDM_CHOOSE_FOLDER,
    IDM_HUB,
    IDM_CAPTURE,
    IDM_START_ENABLED,        // PicoStart on or off
    IDM_START_SETTINGS,
    IDM_TASKBAR_ENABLED,      // PicoBar on or off
    IDM_TASKBAR_SETTINGS,
};

void TrayAdd(HWND hwnd);      // also called after Explorer restarts (TaskbarCreated)
void TrayRemove(HWND hwnd);
void TraySetState(HWND hwnd, TrayState state, const wchar_t* tooltip);

// Windows shows it as a toast. flags: NIIF_INFO, NIIF_WARNING or NIIF_ERROR.
void TrayBalloon(HWND hwnd, DWORD flags, const wchar_t* title, const wchar_t* text);

// Shows menu at the cursor and destroys it. Returns the chosen command id or 0.
// theme: PicoShot's [ui] theme (THEME_*); dark gives Windows' dark menu.
int TrayShowMenu(HWND hwnd, HMENU menu, int theme);
