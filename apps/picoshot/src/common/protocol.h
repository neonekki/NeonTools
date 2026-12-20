// The PicoKit control contract. docs/INTEGRATION.md documents every value here.
// Numbers are part of the public contract: never renumber, only add.
#pragma once

// The daemon's hidden top-level window. Find it with FindWindowW(kDaemonWindowClass, nullptr).
#define PICOSHOT_DAEMON_WINDOW_CLASS L"Pico.Picod"   // Picod.exe hosts the PicoShot daemon since Pico 1

// RegisterWindowMessageW(PICOSHOT_COMMAND_MESSAGE) gives the message id.
// Send it with wParam = command, lParam = 0. The return value is the result.
// WM_COPYDATA with dwData = command does the same (lpData is ignored in v1).
#define PICOSHOT_COMMAND_MESSAGE L"PicoShot.Command"

// Named mutexes.
#define PICOSHOT_DAEMON_MUTEX L"Local\\PicoSupervisor"
#define PICOSHOT_CAPTURE_MUTEX L"Local\\PicoShotCapture"
#define PICOSHOT_STANDBY_EVENT_FMT L"Local\\Pico.CaptureGo.%lu"   // Picod pid; wakes the waiting capture

enum PicoShotCommand {
    PICOSHOT_CMD_RELOAD = 1,       // re-read settings.ini, re-arm hotkey, re-apply startup. Returns 1
    PICOSHOT_CMD_ENABLE = 2,       // set [general] enabled=true in settings.ini and arm the hotkey. Returns 1
    PICOSHOT_CMD_DISABLE = 3,      // set [general] enabled=false and disarm the hotkey. Returns 1
    PICOSHOT_CMD_GET_STATUS = 4,   // returns the status value below
    PICOSHOT_CMD_QUIT = 5,         // clean exit, returns 1 before the window closes
    PICOSHOT_CMD_CAPTURE = 6,      // reserved, not in v1. Returns 0
    PICOSHOT_CMD_GET_VERSION = 7,  // returns (major << 16) | (minor << 8) | patch
    // Pico: the other apps Picod runs. The Hub sends these. Each returns 1.
    PICOD_CMD_START_ON = 8,        // PicoStart -enable (it asks for admin), then it runs as Picod's child
    PICOD_CMD_START_OFF = 9,       // PicoStart turns itself off and exits
    PICOD_CMD_START_SETTINGS = 10, // PicoStart opens its own settings page (its settings live in the menu)
    PICOD_CMD_TASKBAR_ON = 11,     // [general] enabled=true in PicoBar's settings.ini, then apply
    PICOD_CMD_TASKBAR_OFF = 12,    // [general] enabled=false; the look stays until Explorer restarts
    PICOD_CMD_TASKBAR_APPLY = 13,  // TaskbarLite.exe --apply, when PicoBar is on
    PICOSHOT_CMD_INTERNAL_ALREADY_RUNNING = 100,   // sent by a second Picod.exe; not for PicoKit
    PICOSHOT_CMD_INTERNAL_NOTIFY = 101,  // WM_COPYDATA only, from PicoShot.exe: lpData is a
                                        // PicoShotNotify. Shows a tray notification. Returns 1
};

// Payload of PICOSHOT_CMD_INTERNAL_NOTIFY. The capture process has no tray icon, so it asks
// the daemon to show its errors (a failed save, a busy clipboard).
#define PICOSHOT_NOTIFY_INFO 0
#define PICOSHOT_NOTIFY_WARNING 1
#define PICOSHOT_NOTIFY_ERROR 2
struct PicoShotNotify {
    unsigned level;          // PICOSHOT_NOTIFY_*
    wchar_t text[256];       // zero-terminated
};

// GET_STATUS result: flags in bits 0-15, last error code (PicoShotError) in bits 16-31.
enum PicoShotStatusFlags {
    PICOSHOT_STATUS_RUNNING = 0x0001,           // always set when the daemon answers
    PICOSHOT_STATUS_ENABLED = 0x0002,           // [general] enabled is true
    PICOSHOT_STATUS_HOTKEY_ACTIVE = 0x0004,     // a hotkey press will start a capture
    PICOSHOT_STATUS_TAKEOVER_ACTIVE = 0x0008,   // the Win+Shift+S keyboard hook is installed
    PICOSHOT_STATUS_SETTINGS_WARNING = 0x0010,  // settings.ini had unreadable or invalid values
    PICOSHOT_STATUS_STARTUP_REGISTERED = 0x0020,// the HKCU Run entry exists
    PICOD_STATUS_START_ENABLED = 0x0040,        // PicoStart's [general] enabled is true
    PICOD_STATUS_START_RUNNING = 0x0080,        // Picod's PicoStart child is running
    PICOD_STATUS_TASKBAR_ENABLED = 0x0100,      // PicoBar's [general] enabled is true
};

enum PicoShotError {
    PICOSHOT_ERR_NONE = 0,
    PICOSHOT_ERR_HOTKEY_TAKEN = 1,        // RegisterHotKey failed: another program owns the combo
    PICOSHOT_ERR_HOOK_FAILED = 2,         // SetWindowsHookExW failed
    PICOSHOT_ERR_SETTINGS_UNREADABLE = 3, // settings.ini exists but could not be read or is not UTF-8
    PICOSHOT_ERR_SETTINGS_INVALID = 4,    // some values were invalid and fell back to defaults
    PICOSHOT_ERR_SETTINGS_NEWER = 5,      // schema_version is newer than this build understands
    PICOSHOT_ERR_SETTINGS_WRITE = 6,      // settings.ini or its folder could not be written
    PICOSHOT_ERR_STARTUP_KEY = 7,         // the HKCU Run entry could not be written or removed
    PICOSHOT_ERR_SPAWN_FAILED = 8,        // PicoShot.exe could not be started
    PICOSHOT_ERR_CAPTURE_CRASHED = 9,     // PicoShot.exe ended with a crash code; that screenshot is lost
};

#define PICOSHOT_STATUS_ERROR(status) ((unsigned)(((status) >> 16) & 0xFFFF))
