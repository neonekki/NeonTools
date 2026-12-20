// One AppUserModelID for every Pico process. Task Manager puts processes that share an app
// ID in one group, so Picod, PicoStart, a PicoShot capture and the Hub show as one "Pico" row.
// Without it, a child process that opens a window (PicoStart's menu, a capture) gets its own row.
// The installer gives the Hub's Start shortcut the same ID, so a pinned Hub matches its window.
#pragma once
#include <windows.h>
#include <shobjidl.h>

#define PICO_APP_ID L"Pico.Suite"

// Call first thing in wWinMain, before any window exists.
inline void PicoSetAppId() { SetCurrentProcessExplicitAppUserModelID(PICO_APP_ID); }
