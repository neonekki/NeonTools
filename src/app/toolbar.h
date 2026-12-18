// The annotation toolbar: one rounded row attached to the selection. Select and the drawing
// tools, the palette dots, the custom color swatch, the thickness button, undo, redo, then
// Save, Copy, Confirm, Cancel. The custom swatch and the thickness button open a popover:
// a hue and saturation/brightness picker, or a thickness slider.
// Layout and hit testing are in virtual-screen pixels; drawing goes through a Canvas.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "tools/canvas.h"

// Hit ids. Tools are TB_TOOL + TOOL_* id, palette dots TB_COLOR + index.
enum { TB_NONE = -1, TB_TOOL = 0, TB_COLOR = 10, TB_CUSTOM = 16, TB_WIDTH = 20, TB_UNDO, TB_REDO, TB_SAVE, TB_COPY,
       TB_CONFIRM, TB_CANCEL };

// Popover kinds, and the parts TbPopHit returns.
enum { POP_NONE = 0, POP_COLOR, POP_WIDTH };
enum { POPHIT_OUTSIDE = -1, POPHIT_BACK = 0, POPHIT_SV, POPHIT_HUE, POPHIT_TRACK };

const int kTbMaxItems = 24;
const int kMinStrokeWidth = 1, kMaxStrokeWidth = 64;   // thickness slider range, pixels at 100%

struct TbColors {
    DWORD back, edge, icon, hover, accent, accentIcon;   // 0xRRGGBB
};

struct TbState {             // what the buttons show
    int tool;                // TOOL_*
    int colorIndex;          // palette index, or paletteCount for the custom color
    DWORD custom;            // custom color, 0xRRGGBB
    int widthPx;             // thickness at 100% scaling
    bool canUndo, canRedo;
};

struct Toolbar {
    bool visible;
    bool frost;              // bar_style=blur
    bool dark;
    int monitor;
    UINT dpi;
    RECT monRect;            // the monitor the toolbar is on
    HFONT tipFont;
    UINT tipDpi;
    RECT box;
    RECT items[kTbMaxItems];
    int ids[kTbMaxItems];
    int count;
    int hover;               // hit id under the cursor
    RECT tip;                // tooltip box of the hovered item, empty if none
    wchar_t tipText[48];
    TbColors colors;
    const Settings* s;
    bool popBelow;           // popovers open below the toolbar (it sits below the selection)
    int pop;                 // POP_*
    RECT popBox;             // the open popover, empty if none
    RECT popSv, popHue;      // color: saturation/brightness square and hue bar
    RECT popSwatch;          // color: preview of the picked color, hex text to its right
    RECT popTrack;           // thickness: slider track, the knob center runs left to right
    float hue, sat, val;     // color popover state: 0..360, 0..1, 0..1
};

void TbInit(Toolbar* tb, const Settings* s);
void TbFree(Toolbar* tb);

// Places the toolbar for the selection sel ([ui] toolbar_position), or hides it when show is false.
void TbPlace(Toolbar* tb, bool show, RECT sel, const MonitorFrame* frames, int count);
// Sets the hovered item and its tooltip. measureDC is any memory DC.
void TbSetHover(Toolbar* tb, int hit, HDC measureDC);

int TbHitTest(const Toolbar* tb, POINT p);
RECT TbExtent(const Toolbar* tb);   // box plus the tooltip, empty when hidden

// Draws into c; c->dc is needed for the tooltip text.
void TbDraw(const Toolbar* tb, Canvas* c, const TbState* st);

// Frosted panel for bar_style=blur: the frozen screen under box (c->source), blurred by
// blurPx, tinted with tint at tintAlpha, inside an edge line. Corner radius r.
// True when drawn or when box is outside the clip (nothing to draw). False when there is
// no source or no memory; the caller then draws a solid panel.
bool DrawFrost(Canvas* c, RECT box, float r, int blurPx, DWORD tint, int tintAlpha, DWORD edge);
// The tint alpha for a theme: dark panels keep more of the screen than light ones.
int FrostAlpha(bool dark);

// Name and shortcut of an item, for tooltips and logs.
void TbItemName(int id, wchar_t* out, int cch);

// Opens popover kind under its toolbar button. color seeds the picker. Closes any other.
void TbOpenPop(Toolbar* tb, int kind, DWORD color);
void TbClosePop(Toolbar* tb);
int TbPopHit(const Toolbar* tb, POINT p);   // POPHIT_*
// Moves the picker or the slider to p for part (POPHIT_SV, _HUE or _TRACK). Sets *color or
// *widthPx; returns true when the value changed.
bool TbPopDrag(Toolbar* tb, int part, POINT p, DWORD* color, int* widthPx);

int SliderWidth(float t);                                    // 0..1 to a thickness, finer at the thin end
float SliderPos(int widthPx);
