// The frozen-screen overlay: one borderless topmost window per monitor, each showing its
// monitor's frame dimmed, with the selection drawn undimmed on top. Drawn with GDI.
//
// Phase 2 input:
//   drag            select a region (it can cross monitors)
//   Enter, double-click inside the selection   confirm ([after_capture] on_confirm)
//   Ctrl+C          copy
//   right-click     clear the selection, or cancel when there is none
//   Esc, Alt+F4     cancel
// A display change while the overlay is open cancels the capture.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"

enum OverlayAction { OVERLAY_CANCEL = 0, OVERLAY_CONFIRM, OVERLAY_COPY, OVERLAY_FAILED };

struct OverlayTiming {
    LARGE_INTEGER shown;      // QPC after the compositor has shown every overlay window
    int foregroundStep;       // how the overlay got keyboard focus: 1 directly, 2 after an
                              // injected zero mouse move, 3 by thread-input attach, 0 failed
};

// Creates the windows and runs the message loop until the user finishes. The windows are
// hidden on return but still exist: one of them owns the clipboard data. Call
// OverlayReleaseGraphics before freeing the frames, and OverlayDestroy when the export is done.
OverlayAction OverlayRun(const MonitorFrame* frames, int count, const Settings* s, RECT* selection,
                         OverlayTiming* timing);

HWND OverlayOwnerWindow();
void OverlayReleaseGraphics();   // frees the GDI objects; the frame DIBs are no longer selected
void OverlayDestroy();
