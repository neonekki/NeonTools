// The apps Picod runs besides PicoShot: PicoStart as a child process, PicoBar as a short
// TaskbarLite.exe run that styles the taskbar and exits. Each app's on/off switch is
// [general] enabled in its own settings.ini, so Picod, the Hub and a person all edit one place.
#pragma once
#include <windows.h>

// PicoHook.dll posts this to Picod's window when the Win key or Start button finds no PicoStart
// menu. wParam: PicoHook's toggle bits. Picod then starts PicoStart as its child.
#define PICOD_OPEN_START_MESSAGE L"Pico.OpenStart"

// True when <install>\\<folder>\\Pico.exe exists: setup may leave an app out.
bool AppsInstalled(const wchar_t* folder);
// setup's choice for an app (key picostart, picoshot or picobar) from <install>\\defaults.ini. False: none there.
bool AppsDefault(const wchar_t* key, bool* on);
// Gives PicoStart and PicoBar setup's choice when this user's settings.ini has no enabled value yet.
void AppsSeedDefaults();
bool AppsStartEnabled();
bool AppsTaskbarEnabled();
bool AppsSetTaskbarEnabled(bool on);

// Starts PicoStart.exe -child plus args, unless Picod's copy is already running.
// A PicoStart that runs already (after a Picod restart) is adopted. False if it could not start.
bool AppsStartLaunch(const wchar_t* args);
HANDLE AppsStartProcess();          // null when none is watched
// PicoStart ended: true when it crashed and should be started again.
bool AppsStartExited();
// Asks PicoStart to turn itself off and exit (cmd 1) or to show its settings (cmd 2).
bool AppsStartCommand(WPARAM cmd);

// Runs TaskbarLite.exe with args (always with --picod) as a child. False if it could not start.
bool AppsTaskbarRun(const wchar_t* args);
