// The annotation toolbar: one rounded row attached to the selection. Select and the drawing
// tools, the palette dots, the custom color swatch, the thickness button, undo, redo, then
// Save, Finish, Cancel. The custom swatch and the thickness button open a popover: a hue and
// saturation/brightness picker, or a thickness slider.
// The text format bar is a second row on the far side of the toolbar from the selection,
// shown for text: font family, font size, bold, italic, underline. Family and size open a
// scrolling list; the family list holds the fonts installed on this PC.
// Layout and hit testing are in virtual-screen pixels; drawing goes through a Canvas.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "core/capture.h"
#include "tools/canvas.h"
#include "tools/tool.h"

// Hit ids. Tools are TB_TOOL + TOOL_* id, palette dots TB_COLOR + index.
enum { TB_NONE = -1, TB_TOOL = 0, TB_COLOR = 10, TB_CUSTOM = 16, TB_WIDTH = 20, TB_UNDO, TB_REDO, TB_SAVE, TB_COPY,
       TB_CONFIRM, TB_CANCEL, TB_FONT = 30, TB_FONT_SIZE, TB_BOLD, TB_ITALIC, TB_UNDERLINE };

// Popover kinds, and the parts TbPopHit returns. A list row i is POPHIT_ROW + i.
enum { POP_NONE = 0, POP_COLOR, POP_WIDTH, POP_FONT, POP_SIZE };
enum { POPHIT_OUTSIDE = -1, POPHIT_BACK = 0, POPHIT_SV, POPHIT_HUE, POPHIT_TRACK, POPHIT_SCROLL, POPHIT_ROW = 100 };

const int kTbMaxItems = 32;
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
    const TextStyle* text;   // the format bar's values; face empty means defaultFace
    const wchar_t* defaultFace;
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
    int count;               // main items first, then the format bar's
    int mainCount;
    bool textBar;            // the format bar is shown
    RECT fbox;               // the format bar, empty when hidden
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
    RECT popRows, popBar;    // list: the rows, the scroll bar track
    int rowH, rowsShown;     // list: row height, rows that fit
    int listScroll;          // list: first row shown
    int listSel;             // list: the current value's row, moved by the arrow keys and typing
    int listHover;           // list: row under the cursor, -1 if none
};

void TbInit(Toolbar* tb, const Settings* s);
void TbFree(Toolbar* tb);

// Places the toolbar for the selection sel ([ui] toolbar_position), or hides it when show is false.
void TbPlace(Toolbar* tb, bool show, RECT sel, const MonitorFrame* frames, int count);
// Sets the hovered item and its tooltip. measureDC is any memory DC.
void TbSetHover(Toolbar* tb, int hit, HDC measureDC);

int TbHitTest(const Toolbar* tb, POINT p);
bool TbContains(const Toolbar* tb, POINT p);   // on the toolbar or the format bar
// Shows or hides the format bar. Closes a family or size list when it hides.
void TbShowText(Toolbar* tb, bool show);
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
// Opens the family (POP_FONT) or size (POP_SIZE) list with the row of face or size picked.
void TbOpenList(Toolbar* tb, int kind, const wchar_t* face, int size);
void TbListScroll(Toolbar* tb, int rows);        // positive scrolls down
void TbListSelect(Toolbar* tb, int row);         // picks row and scrolls it into view
bool TbListFind(Toolbar* tb, const wchar_t* prefix);   // picks the first row starting with prefix
int TbListCount(const Toolbar* tb);
const wchar_t* TbFontAt(int row);                // a family list row
int TbSizeAt(int row);                           // a size list row, pixels at 100%
int TbSizeStep(int size, int dir);               // the next listed size up (dir 1) or down (-1)
// Moves the picker or the slider to p for part (POPHIT_SV, _HUE or _TRACK), or the list's
// scroll bar (POPHIT_SCROLL). Sets *color or *widthPx; returns true when something moved.
bool TbPopDrag(Toolbar* tb, int part, POINT p, DWORD* color, int* widthPx);

int SliderWidth(float t);                                    // 0..1 to a thickness, finer at the thin end
float SliderPos(int widthPx);
