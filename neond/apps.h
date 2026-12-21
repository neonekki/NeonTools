// The apps Neond runs besides NeonSnip: NeonStart as a child process, NeonBar as a short
// TaskbarLite.exe run that styles the taskbar and exits. Each app's on/off switch is
// [general] enabled in its own settings.ini, so Neond, the Hub and a person all edit one place.
#pragma once
#include <windows.h>

// NeonHook.dll posts this to Neond's window when the Win key or Start button finds no NeonStart
// menu. wParam: NeonHook's toggle bits. Neond then starts NeonStart as its child.
#define NEOND_OPEN_START_MESSAGE L"NeonTools.OpenStart"

// True when <install>\\<folder>\\NeonTools.exe exists: setup may leave an app out.
bool AppsInstalled(const wchar_t* folder);
// setup's choice for an app (key neonstart, neonsnip or neonbar) from <install>\\defaults.ini. False: none there.
bool AppsDefault(const wchar_t* key, bool* on);
// Gives NeonStart and NeonBar setup's choice when this user's settings.ini has no enabled value yet.
void AppsSeedDefaults();
bool AppsStartEnabled();
bool AppsTaskbarEnabled();
bool AppsSetTaskbarEnabled(bool on);

// Starts NeonStart.exe -child plus args, unless Neond's copy is already running.
// A NeonStart that runs already (after a Neond restart) is adopted. False if it could not start.
bool AppsStartLaunch(const wchar_t* args);
HANDLE AppsStartProcess();          // null when none is watched
// NeonStart ended: true when it crashed and should be started again.
bool AppsStartExited();
// Asks NeonStart to turn itself off and exit (cmd 1) or to show its settings (cmd 2).
bool AppsStartCommand(WPARAM cmd);

// Runs TaskbarLite.exe with args (always with --neond) as a child. False if it could not start.
bool AppsTaskbarRun(const wchar_t* args);
