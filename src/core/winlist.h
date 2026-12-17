// Top-level window list for window mode. Built before the overlay exists, so the overlay
// is never in it (PLAN.md 3.2). Rectangles are DWM extended frame bounds in physical
// virtual-screen pixels: the drop shadow is excluded.
#pragma once
#include <windows.h>

struct WindowItem {
    RECT rc;
};

const int kMaxWindows = 512;

// Fills out in z-order, topmost first. Skips hidden, minimized, cloaked (other virtual
// desktops, suspended apps), click-through and fully transparent windows, the desktop, and
// windows outside bounds. Returns the count.
int WindowsEnumerate(WindowItem* out, int max, RECT bounds);

// Index of the first (topmost) window containing p, or -1.
int WindowsHitTest(const WindowItem* items, int count, POINT p);
