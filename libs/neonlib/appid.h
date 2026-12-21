// One AppUserModelID for every NeonTools process. Task Manager puts processes that share an app
// ID in one group, so Neond, NeonStart, a NeonSnip capture and the Hub show as one "NeonTools" row.
// Without it, a child process that opens a window (NeonStart's menu, a capture) gets its own row.
// The installer gives the Hub's Start shortcut the same ID, so a pinned Hub matches its window.
#pragma once
#include <windows.h>
#include <shobjidl.h>

#define NEONTOOLS_APP_ID L"NeonTools.Suite"

// Call first thing in wWinMain, before any window exists.
inline void NeonSetAppId() { SetCurrentProcessExplicitAppUserModelID(NEONTOOLS_APP_ID); }
