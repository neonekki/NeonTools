// The Toolkit control contract. docs/INTEGRATION.md documents every value here.
// Numbers are part of the public contract: never renumber, only add.
#pragma once

// The daemon's hidden top-level window. Find it with FindWindowW(kDaemonWindowClass, nullptr).
#define NEONSNIP_DAEMON_WINDOW_CLASS L"NeonTools.Neond"   // Neond.exe hosts the NeonSnip daemon since NeonTools 1

// RegisterWindowMessageW(NEONSNIP_COMMAND_MESSAGE) gives the message id.
// Send it with wParam = command, lParam = 0. The return value is the result.
// WM_COPYDATA with dwData = command does the same (lpData is ignored in v1).
#define NEONSNIP_COMMAND_MESSAGE L"NeonSnip.Command"

// Named mutexes.
#define NEONSNIP_DAEMON_MUTEX L"Local\\NeonToolsSupervisor"
#define NEONSNIP_CAPTURE_MUTEX L"Local\\NeonSnipCapture"
#define NEONSNIP_STANDBY_EVENT_FMT L"Local\\NeonTools.CaptureGo.%lu"   // Neond pid; wakes the waiting capture

enum NeonSnipCommand {
    NEONSNIP_CMD_RELOAD = 1,       // re-read settings.ini, re-arm hotkey, re-apply startup. Returns 1
    NEONSNIP_CMD_ENABLE = 2,       // set [general] enabled=true in settings.ini and arm the hotkey. Returns 1
    NEONSNIP_CMD_DISABLE = 3,      // set [general] enabled=false and disarm the hotkey. Returns 1
    NEONSNIP_CMD_GET_STATUS = 4,   // returns the status value below
    NEONSNIP_CMD_QUIT = 5,         // clean exit, returns 1 before the window closes
    NEONSNIP_CMD_CAPTURE = 6,      // reserved, not in v1. Returns 0
    NEONSNIP_CMD_GET_VERSION = 7,  // returns (major << 16) | (minor << 8) | patch
    // NeonTools: the other apps Neond runs. The Hub sends these. Each returns 1.
    NEOND_CMD_START_ON = 8,        // NeonStart -enable (it asks for admin), then it runs as Neond's child
    NEOND_CMD_START_OFF = 9,       // NeonStart turns itself off and exits
    NEOND_CMD_START_SETTINGS = 10, // NeonStart opens its own settings page (its settings live in the menu)
    NEOND_CMD_TASKBAR_ON = 11,     // [general] enabled=true in NeonBar's settings.ini, then apply
    NEOND_CMD_TASKBAR_OFF = 12,    // [general] enabled=false; the look stays until Explorer restarts
    NEOND_CMD_TASKBAR_APPLY = 13,  // TaskbarLite.exe --apply, when NeonBar is on
    NEONSNIP_CMD_INTERNAL_ALREADY_RUNNING = 100,   // sent by a second Neond.exe; not for Toolkit
    NEONSNIP_CMD_INTERNAL_NOTIFY = 101,  // WM_COPYDATA only, from NeonSnip.exe: lpData is a
                                        // NeonSnipNotify. Shows a tray notification. Returns 1
};

// Payload of NEONSNIP_CMD_INTERNAL_NOTIFY. The capture process has no tray icon, so it asks
// the daemon to show its errors (a failed save, a busy clipboard).
#define NEONSNIP_NOTIFY_INFO 0
#define NEONSNIP_NOTIFY_WARNING 1
#define NEONSNIP_NOTIFY_ERROR 2
struct NeonSnipNotify {
    unsigned level;          // NEONSNIP_NOTIFY_*
    wchar_t text[256];       // zero-terminated
};

// GET_STATUS result: flags in bits 0-15, last error code (NeonSnipError) in bits 16-31.
enum NeonSnipStatusFlags {
    NEONSNIP_STATUS_RUNNING = 0x0001,           // always set when the daemon answers
    NEONSNIP_STATUS_ENABLED = 0x0002,           // [general] enabled is true
    NEONSNIP_STATUS_HOTKEY_ACTIVE = 0x0004,     // a hotkey press will start a capture
    NEONSNIP_STATUS_TAKEOVER_ACTIVE = 0x0008,   // the Win+Shift+S keyboard hook is installed
    NEONSNIP_STATUS_SETTINGS_WARNING = 0x0010,  // settings.ini had unreadable or invalid values
    NEONSNIP_STATUS_STARTUP_REGISTERED = 0x0020,// the HKCU Run entry exists
    NEOND_STATUS_START_ENABLED = 0x0040,        // NeonStart's [general] enabled is true
    NEOND_STATUS_START_RUNNING = 0x0080,        // Neond's NeonStart child is running
    NEOND_STATUS_TASKBAR_ENABLED = 0x0100,      // NeonBar's [general] enabled is true
};

enum NeonSnipError {
    NEONSNIP_ERR_NONE = 0,
    NEONSNIP_ERR_HOTKEY_TAKEN = 1,        // RegisterHotKey failed: another program owns the combo
    NEONSNIP_ERR_HOOK_FAILED = 2,         // SetWindowsHookExW failed
    NEONSNIP_ERR_SETTINGS_UNREADABLE = 3, // settings.ini exists but could not be read or is not UTF-8
    NEONSNIP_ERR_SETTINGS_INVALID = 4,    // some values were invalid and fell back to defaults
    NEONSNIP_ERR_SETTINGS_NEWER = 5,      // schema_version is newer than this build understands
    NEONSNIP_ERR_SETTINGS_WRITE = 6,      // settings.ini or its folder could not be written
    NEONSNIP_ERR_STARTUP_KEY = 7,         // the HKCU Run entry could not be written or removed
    NEONSNIP_ERR_SPAWN_FAILED = 8,        // NeonSnip.exe could not be started
    NEONSNIP_ERR_CAPTURE_CRASHED = 9,     // NeonSnip.exe ended with a crash code; that screenshot is lost
};

#define NEONSNIP_STATUS_ERROR(status) ((unsigned)(((status) >> 16) & 0xFFFF))
