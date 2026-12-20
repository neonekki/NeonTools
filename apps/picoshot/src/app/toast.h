// The confirmation toast ([after_capture] show_toast): a small black card at the bottom
// right of the monitor that held the capture, with a thumbnail, what happened, and the file
// name. A click opens the folder with the file selected. It fades out after
// toast_duration_ms.
//
// The capture process stays alive while a toast shows, after freeing its frames. A new
// capture closes every toast before it grabs the screen (ToastCloseOthers), so a toast is
// never part of a screenshot.
#pragma once
#include <windows.h>
#include "core/capture.h"

// Shows a toast. img (may be null) is copied into a thumbnail at once. monitor is the
// monitor rectangle in virtual-screen pixels, dpi its DPI. path may be null or empty.
void ToastShow(const wchar_t* title, const wchar_t* path, const Image* img, RECT monitor, UINT dpi, int durationMs);

// Opens Explorer on the folder of path with the file selected (open_folder_after_save, toast click).
void ShowInFolder(const wchar_t* path);

// Runs messages until every toast is gone. Returns at once when none is open.
void ToastRunUntilClosed();

// Closes the toasts of other PicoShot processes and waits for the compositor to drop them.
void ToastCloseOthers();
