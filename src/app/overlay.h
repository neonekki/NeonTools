// The frozen-screen overlay: one borderless topmost window per monitor, each showing its
// monitor's frame dimmed, with the selection drawn undimmed on top. Drawn with GDI.
//
// The mode bar (Region | Window | Fullscreen | v) sits at the top center of the monitor
// under the cursor and follows it to other monitors.
//
// Input:
//   Region mode       drag to select (it can cross monitors)
//   Window mode       hover highlights the window under the cursor, click selects it
//   Fullscreen mode   hover highlights the monitor (or all, per fullscreen_default_target),
//                     click selects it. The Fullscreen button selects the default target at
//                     once; its dropdown lists Current monitor, Monitor 1..n, All monitors
//   drag in any mode  switches to Region and selects the dragged rectangle
//   R, W, F           the three mode buttons
//   Enter, double-click inside the selection   confirm ([after_capture] on_confirm)
//   Ctrl+C            copy
//   right-click       close the dropdown, else clear the selection, else cancel
//   Esc               close the dropdown, else cancel. Alt+F4 cancels
// A display change while the overlay is open cancels the capture.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "core/winlist.h"

enum OverlayAction { OVERLAY_CANCEL = 0, OVERLAY_CONFIRM, OVERLAY_COPY, OVERLAY_FAILED };

struct OverlayInput {
    const MonitorFrame* frames;
    int count;
    const WindowItem* windows;   // z-order, topmost first, built before the overlay exists
    int windowCount;
    const Settings* settings;
    int startMode;               // MODE_* from settings.h
};

struct OverlayResult {
    RECT selection;              // virtual-screen pixels
    int mode;                    // mode when the user finished, for {mode} and state.ini
    LARGE_INTEGER shown;         // QPC after the compositor has shown every overlay window
    int foregroundStep;          // how the overlay got keyboard focus: 1 directly, 2 after an
                                 // injected zero mouse move, 3 by thread-input attach, 0 failed
};

// Creates the windows and runs the message loop until the user finishes. The windows are
// hidden on return but still exist: one of them owns the clipboard data. Call
// OverlayReleaseGraphics before freeing the frames, and OverlayDestroy when the export is done.
OverlayAction OverlayRun(const OverlayInput* in, OverlayResult* out);

HWND OverlayOwnerWindow();
void OverlayReleaseGraphics();   // frees the GDI objects; the frame DIBs are no longer selected
void OverlayDestroy();
