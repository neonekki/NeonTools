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
//
// With a finished selection the toolbar appears and the selection gets 8 handles; dragging
// a handle resizes the selection, which is the crop. The arrow keys move it by 1 px;
// Shift+arrows move its right and bottom edges. Inside the selection:
//   Pen, Rectangle, Arrow   drag to draw; Shift makes a square, or snaps the arrow to 45 degrees
//   Text              click to place, type, Enter or a click elsewhere commits,
//                     Shift+Enter starts a line, Esc drops the text
//   Select            click a shape to pick it, drag to move, drag its handles to resize,
//                     Delete removes it; color and width buttons restyle it;
//                     double-click on an empty spot confirms
//   V P B A T         Select, Pen, Rectangle, Arrow, Text;  1..6 colors;  mouse wheel width
//   Ctrl+Z, Ctrl+Y (or Ctrl+Shift+Z)   undo, redo
//   Enter             confirm ([after_capture] on_confirm)
//   Ctrl+C            copy
//   Ctrl+S            save to the configured folder
//   right-click       close the dropdown, else commit text, else unpick, else clear the
//                     selection, else cancel
//   Esc               close the dropdown, else cancel. Alt+F4 cancels
// Annotations stay when the selection changes; they are shown and exported clipped to it.
// A display change while the overlay is open cancels the capture.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "core/winlist.h"
#include "tools/tool.h"

// OVERLAY_CONFIRM (Finish) and OVERLAY_COPY copy; OVERLAY_SAVE saves to the folder and
// copies; OVERLAY_SAVE_AS asks for a file and copies once saved. OVERLAY_DONE: the export
// already ran inside the overlay (Save As, or Copy with close_after_copy=false).
enum OverlayAction { OVERLAY_CANCEL = 0, OVERLAY_CONFIRM, OVERLAY_COPY, OVERLAY_FAILED, OVERLAY_SAVE, OVERLAY_DONE,
                     OVERLAY_SAVE_AS };

struct OverlayResult;
// Exports while the overlay stays on screen: Save As (the dialog shows over the frozen
// screen) and Copy when close_after_copy is false. now holds the selection and shapes at
// this moment. Returns true when the overlay should close.
typedef bool (*OverlayExportFn)(OverlayAction action, const OverlayResult* now, void* ctx);

struct OverlayInput {
    const MonitorFrame* frames;
    int count;
    const WindowItem* windows;   // z-order, topmost first, built before the overlay exists
    int windowCount;
    const Settings* settings;
    int startMode;               // MODE_* from settings.h
    DWORD customColor;           // 0xRRGGBB the custom color swatch starts with (state.ini)
    OverlayExportFn exportNow;   // may be null: Save and Copy then always close first
    void* exportCtx;
    TextStyle textStyle;         // the text format bar starts with this (state.ini)
};

struct OverlayResult {
    RECT selection;              // virtual-screen pixels
    int mode;                    // mode when the user finished, for {mode} and state.ini
    DWORD customColor;           // custom color when the user finished, for state.ini
    TextStyle textStyle;         // text format bar values when the user finished, for state.ini
    LARGE_INTEGER shown;         // QPC after the compositor has shown every overlay window
    int foregroundStep;          // how the overlay got keyboard focus: 1 directly, 2 after an
                                 // injected zero mouse move, 3 by thread-input attach, 0 failed
    const Shape* shapes;         // annotations in drawing order, valid until OverlayDestroy
    int shapeCount;
    int paints;                  // WM_PAINT count and QPC ticks spent in them, for the log
    long long paintTicks, paintMaxTicks;
};

// Creates the windows and runs the message loop until the user finishes. The windows are
// hidden on return but still exist: one of them owns the clipboard data. Call
// OverlayReleaseGraphics before freeing the frames, and OverlayDestroy when the export is done.
OverlayAction OverlayRun(const OverlayInput* in, OverlayResult* out);

HWND OverlayOwnerWindow();
HWND OverlayWindowAt(POINT p);   // the overlay window of the monitor holding p, for dialogs
void OverlayReleaseGraphics();   // frees the GDI objects; the frame DIBs are no longer selected
void OverlayDestroy();
