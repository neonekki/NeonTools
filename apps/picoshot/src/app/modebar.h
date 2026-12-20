// The mode bar: Region | Window | Fullscreen | v, at the top center of one monitor, plus
// the Fullscreen dropdown (Current monitor, Monitor 1..n, All monitors). Layout and hit
// testing work in virtual-screen pixels; drawing goes into any DC whose origin is set so
// that virtual-screen pixels can be used directly.
#pragma once
#include <windows.h>
#include "tools/canvas.h"
#include "core/capture.h"

// Hit test results. Dropdown items are BAR_ITEM + index: 0 is Current monitor, 1..n the
// monitors in frame order, n + 1 All monitors.
enum { BAR_NONE = -1, BAR_REGION = 0, BAR_WINDOW = 1, BAR_FULLSCREEN = 2, BAR_ARROW = 3, BAR_BACK = 4,
       BAR_ITEM = 100 };

struct BarColors {
    COLORREF back, edge, text, hover, selected, selectedText;
};

struct ModeBar {
    int monitor;                 // frame index the bar sits on
    UINT dpi;
    HFONT font;
    RECT box;                    // the whole bar
    RECT seg[4];                 // BAR_REGION .. BAR_ARROW
    bool menuOpen;
    RECT menu;                   // dropdown panel
    RECT items[kMaxMonitors + 2];
    wchar_t labels[kMaxMonitors + 2][48];
    int itemCount;
    int hover;                   // hit id under the cursor, BAR_NONE if none
    int tipW[4];                 // width of each segment's hover label
    BarColors colors;
};

// theme: THEME_SYSTEM, THEME_DARK or THEME_LIGHT from settings.h. THEME_SYSTEM reads the
// Windows app mode (AppsUseLightTheme).
bool ThemeIsDark(int theme);
void BarInit(ModeBar* bar, int theme);
void BarFree(ModeBar* bar);

// Places the bar at the top center of frames[monitor]. measureDC is any memory DC.
void BarPlace(ModeBar* bar, HDC measureDC, const MonitorFrame* frames, int count, int monitor);
void BarOpenMenu(ModeBar* bar, HDC measureDC, const MonitorFrame* frames, int count);
void BarCloseMenu(ModeBar* bar);

int BarHitTest(const ModeBar* bar, POINT p);
RECT BarExtent(const ModeBar* bar);   // bar plus the open dropdown or the hover label
RECT BarTip(const ModeBar* bar, const wchar_t** text);   // empty rect when no label shows

// Draws the bar into dc; dc's coordinates are virtual-screen pixels. mode: MODE_* from settings.h.
// frosted: the panels' backgrounds were already drawn (DrawFrost); only their contents are drawn.
// cv: the canvas on the same pixels, for the anti-aliased mode icons; null draws no icons.
void BarDraw(const ModeBar* bar, HDC dc, int mode, bool frosted = false, Canvas* cv = nullptr);
