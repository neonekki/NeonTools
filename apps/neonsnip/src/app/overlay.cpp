#include "app/overlay.h"
#include "tools/effect.h"
#include "tools/render.h"
#include <windowsx.h>
#include <dwmapi.h>
#include <string.h>
#include "app/modebar.h"
#include "app/toolbar.h"
#include "common/log.h"
#include "tools/doc.h"

// Rendering is plain GDI. The one frame copy per monitor stays selected in a memory DC.
// Each paint composes only the invalid rectangles, in bands of kBand rows, in one shared
// band buffer: copy the frame, dim it with GdiAlphaBlend, copy the highlighted rectangle
// back undimmed, draw its border, the annotations, the handles, the size readout, the mode
// bar and the toolbar, then blit the band to the window. No second full-size bitmap exists,
// and no GPU stack is loaded (PERF.md, Phase 2: Direct2D cost about 140 ms and over 100 MB
// on this path). Annotations and the toolbar are anti-aliased by tools/canvas.
//
// Annotations are vectors in virtual-screen pixels, independent of the selection. They are
// shown and exported clipped to the selection, so resizing the selection is the crop.

struct OverlayWindow {
    HWND hwnd;
    const MonitorFrame* frame;
    HDC frameDC;          // holds frame->img.dib
    HGDIOBJ frameOld;
    HFONT font;           // readout font for this monitor's DPI
};

struct OverlayState {
    const MonitorFrame* frames;
    int count;
    const WindowItem* windows;
    int windowCount;
    const Settings* s;
    OverlayWindow win[kMaxMonitors];
    RECT bounds;          // union of all monitors
    int mode;             // MODE_REGION, MODE_WINDOW or MODE_FULLSCREEN
    ModeBar bar;
    POINT cursor;         // last known cursor position
    bool pressed;         // left button down outside the bar
    bool dragging;        // the press moved past kDragThreshold: region drag
    bool hasSel;
    POINT anchor;         // where the press started
    POINT corner;         // the moving corner, also where the size readout sits
    RECT sel;             // virtual-screen pixels, right and bottom exclusive
    RECT readout;         // last readout box, virtual-screen pixels
    OverlayAction action;
    bool done;
    // Shared paint resources.
    HDC bandDC;
    HBITMAP band;
    HGDIOBJ bandOld;
    int bandW;
    HDC blackDC;          // 1x1 black, stretched by GdiAlphaBlend for the dim
    HBITMAP black;
    HGDIOBJ blackOld;
    HBRUSH pillBrush, lightBrush, darkBrush;
    DWORD* bandBits;
    BYTE* mask;           // canvas coverage scratch, one band
    int maskCap;

    // Annotation.
    Toolbar tb;
    bool tbShown;         // toolbar placed for tbSel
    RECT tbSel;
    Doc doc;
    int tool;             // TOOL_*
    int colorIndex;       // palette index, or paletteCount for the custom color
    DWORD customColor;    // 0xRRGGBB, from the color popover
    int widthPx;          // stroke thickness at 100% scaling
    int popPart;          // POPHIT_* being dragged while grab is GRAB_POP
    TextStyle text;       // the text format bar: what new text gets
    wchar_t typeAhead[LF_FACESIZE];   // letters typed into an open font or size list
    int typeLen;
    DWORD typeTick;       // GetTickCount of the last letter; a pause of 1 s starts over
    bool eatReturn;       // Enter picked a list row; its WM_CHAR must not commit the text
    OverlayExportFn exportNow;
    void* exportCtx;
    bool exporting;       // exportNow is running (a dialog may be up); input is ignored
    HWND prevForeground;  // the window that had the foreground before the capture
    bool popRecord;       // pickedBefore holds the picked shape from before that drag
    Shape live;           // shape being drawn or typed, valid while liveActive
    bool liveActive;
    bool editingText;     // live is a text shape taking typed characters
    int grab;             // GRAB_*: what the left button is doing, besides the selection drag
    int handle;           // selection handle 0..7, or the shape handle
    RECT fixedSel;        // the selection when a handle drag started
    POINT grabDelta;      // press point minus the handle point, so a still handle changes nothing
    int picked;           // shape chosen with the Select tool, -1 if none
    Shape pickedBefore;   // its state when a move or handle drag started
    POINT last;           // last point of a move
    RECT dirty;           // annotation area to repaint at the next Change
    int handleHalf;       // half the side of a handle square, at the largest DPI
    // Paint cost after the first frame, for the debug log.
    bool measuring;
    int paints;
    long long paintTicks, paintMaxTicks;
};

enum { GRAB_NONE = 0, GRAB_HANDLE, GRAB_DRAW, GRAB_MOVE, GRAB_SHAPE_HANDLE, GRAB_POP };
static OverlayState g;

static const wchar_t kClass[] = L"NeonSnipOverlay";
static const int kDragThreshold = 3;   // pixels of movement before a press becomes a drag
static const int kBand = 128;          // rows per compose band
static const COLORREF kPill = RGB(0x00, 0x00, 0x00);
static const DWORD kAccent = 0x2F6FEB;
enum { CH_BAR = 1, CH_TB = 2 };   // Change flags: the mode bar or the toolbar must be repainted

// The frozen screen for the blur tool: the frames, limited to the selection.
class FramesSource : public PixelSource {
public:
    void Read(const RECT& r, DWORD* out) const override
    {
        int w = r.right - r.left;
        ZeroMemory(out, (SIZE_T)w * (r.bottom - r.top) * sizeof(DWORD));
        for (int i = 0; i < g.count; i++) {
            const MonitorFrame& f = g.frames[i];
            RECT part;
            if (!IntersectRect(&part, &r, &f.rc)) continue;
            for (int y = part.top; y < part.bottom; y++)
                CopyMemory(out + (SIZE_T)(y - r.top) * w + (part.left - r.left),
                           f.img.px + (SIZE_T)(y - f.rc.top) * f.img.w + (part.left - f.rc.left),
                           (SIZE_T)(part.right - part.left) * sizeof(DWORD));
        }
    }
    RECT Bounds() const override { return g.sel; }
};
static FramesSource g_source;

static OverlayWindow* FromHwnd(HWND hwnd)
{
    for (int i = 0; i < g.count; i++)
        if (g.win[i].hwnd == hwnd) return &g.win[i];
    return nullptr;
}

static int Scale(const OverlayWindow* w, int px)
{
    return MulDiv(px, (int)w->frame->dpi, 96);
}

static int MonitorIndexAt(POINT p)
{
    for (int i = 0; i < g.count; i++)
        if (PtInRect(&g.frames[i].rc, p)) return i;
    return -1;
}

// ---- what is highlighted ----

// The rectangle a click in Fullscreen mode would select: the monitor under p, or all.
static RECT FullscreenTarget(POINT p)
{
    if (g.s->fullscreenDefaultTarget == FS_ALL) return g.bounds;
    int i = MonitorIndexAt(p);
    return g.frames[i < 0 ? 0 : i].rc;
}

static bool OverBar(POINT p)
{
    return BarHitTest(&g.bar, p) != BAR_NONE;
}

// The rectangle shown undimmed: the selection, or what a click would select now.
static bool Highlight(RECT* r)
{
    if (g.dragging || g.hasSel) {
        *r = g.sel;
        return r->right > r->left && r->bottom > r->top;
    }
    if (g.pressed || OverBar(g.cursor) || g.bar.menuOpen) return false;
    if (g.mode == MODE_WINDOW) {
        int i = WindowsHitTest(g.windows, g.windowCount, g.cursor);
        if (i < 0) return false;
        *r = g.windows[i].rc;
        return true;
    }
    if (g.mode == MODE_FULLSCREEN) {
        *r = FullscreenTarget(g.cursor);
        return true;
    }
    return false;
}

// A finished selection: the toolbar, the handles and annotation apply.
static bool Finished()
{
    return g.hasSel && !g.dragging;
}

// Where the readout sits: the moving corner of a drag or a handle, else the cursor.
static POINT ReadoutAnchor()
{
    return (g.dragging || g.grab == GRAB_HANDLE) ? g.corner : g.cursor;
}

// ---- readout ----

static int ReadoutText(const RECT& r, wchar_t* text)
{
    return wsprintfW(text, L"%d \x00D7 %d", r.right - r.left, r.bottom - r.top);
}

// Box of the readout in virtual-screen pixels: below and right of the anchor, flipped to
// stay on the anchor's monitor. Empty when no readout is shown.
static RECT ReadoutBox()
{
    RECT r = {}, h;
    POINT at = ReadoutAnchor();
    if (Finished() && g.grab != GRAB_HANDLE) at = POINT{ g.sel.left, g.sel.top };
    int mi = MonitorIndexAt(at);
    if (mi < 0 || !Highlight(&h) || !g.s->showDimensions) return r;
    OverlayWindow* w = &g.win[mi];
    wchar_t text[96];
    int len = ReadoutText(h, text);
    HGDIOBJ old = SelectObject(g.bandDC, w->font);
    SIZE ts = {};
    GetTextExtentPoint32W(g.bandDC, text, len, &ts);
    SelectObject(g.bandDC, old);
    int pad = Scale(w, 6), gap = Scale(w, 14);
    int bw = ts.cx + 2 * pad, bh = ts.cy + 2 * pad;
    const RECT& m = w->frame->rc;
    if (Finished() && g.grab != GRAB_HANDLE) {
        // Above the top left corner, out of the way of the toolbar; inside when no room.
        int x = h.left, y = h.top - Scale(w, 8) - bh;
        if (y < m.top) y = h.top + Scale(w, 8);
        if (x < m.left) x = m.left;
        if (x + bw > m.right) x = m.right - bw;
        SetRect(&r, x, y, x + bw, y + bh);
        return r;
    }
    int x = at.x + gap, y = at.y + gap;
    if (x + bw > m.right) x = at.x - gap - bw;
    if (y + bh > m.bottom) y = at.y - gap - bh;
    if (x < m.left) x = m.left;
    if (y < m.top) y = m.top;
    SetRect(&r, x, y, x + bw, y + bh);
    return r;
}

// ---- painting ----

static bool EnsureBand(int width)
{
    if (g.band && g.bandW >= width) return true;
    if (g.band) {
        SelectObject(g.bandDC, g.bandOld);
        DeleteObject(g.band);
        g.band = nullptr;
    }
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -kBand;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits;
    g.band = CreateDIBSection(g.bandDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!g.band) return false;
    g.bandOld = SelectObject(g.bandDC, g.band);
    g.bandW = width;
    g.bandBits = (DWORD*)bits;
    if (g.mask) HeapFree(GetProcessHeap(), 0, g.mask);
    g.maskCap = width * kBand;
    g.mask = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, g.maskCap);
    if (!g.mask) g.maskCap = 0;
    return true;
}

// The 8 selection handles: corners and edge midpoints, clockwise from the top left.
static POINT HandlePoint(const RECT& r, int i)
{
    int xs[3] = { r.left - 1, (r.left + r.right) / 2, r.right };
    int ys[3] = { r.top - 1, (r.top + r.bottom) / 2, r.bottom };
    static const int kx[8] = { 0, 1, 2, 2, 2, 1, 0, 0 }, ky[8] = { 0, 0, 0, 1, 2, 2, 2, 1 };
    return POINT{ xs[kx[i]], ys[ky[i]] };
}

static void DrawHandle(Canvas* c, POINT p, int half, DWORD fill)
{
    float l = p.x - half + 0.0f, t = p.y - half + 0.0f, r = p.x + half + 1.0f, b = p.y + half + 1.0f;
    CanvasRoundRect(c, l, t, r, b, 1.5f);
    CanvasFill(c, 0x202020);
    CanvasRoundRect(c, l + 1, t + 1, r - 1, b - 1, 1.0f);
    CanvasFill(c, fill);
}

static int HandleHalfAt(POINT p)
{
    int mi = MonitorIndexAt(p);
    return mi < 0 ? g.handleHalf : MulDiv(4, (int)g.frames[mi].dpi, 96);
}

// Annotations inside the highlight hl, the live shape, the text caret, and the decoration
// of the shape picked with the Select tool.
static void DrawAnnotations(Canvas* band, const RECT& hl)
{
    Canvas c = *band;
    if (!CanvasClip(&c, hl)) return;
    RECT t;
    DrawShapes(g.doc.shapes, g.doc.count, &c);
    if (g.liveActive) {
        if (IntersectRect(&t, &g.live.bounds, &c.clip)) DrawShapeOver(&g.live, g.doc.shapes, g.doc.count, &c);
        if (g.editingText) {
            RECT k = TextCaretRect(&g.live);
            CanvasRoundRect(&c, (float)k.left, (float)k.top, (float)k.right, (float)k.bottom, 0.0f);
            CanvasFill(&c, g.live.color);
        }
    }
    if (g.picked >= 0 && g.picked < g.doc.count) {
        const Shape* sh = &g.doc.shapes[g.picked];
        const ITool* tool = ToolById(sh->tool);
        RECT b = sh->bounds;
        CanvasRectStroke(band, b.left + 0.5f, b.top + 0.5f, b.right - 0.5f, b.bottom - 0.5f, 0.5f);
        CanvasFill(band, kAccent);
        POINT hp[kMaxHandles];
        int n = tool ? tool->Handles(sh, hp) : 0;
        for (int i = 0; i < n; i++) DrawHandle(band, hp[i], HandleHalfAt(hp[i]), 0xFFFFFF);
    }
}

// Composes the client rectangle c (window pixels) band by band and blits it to dc.
static void ComposeRect(OverlayWindow* w, int index, HDC dc, RECT c)
{
    const RECT& m = w->frame->rc;
    int cw = c.right - c.left;
    if (cw <= 0 || c.bottom <= c.top || !EnsureBand(cw)) return;
    BLENDFUNCTION dim = { AC_SRC_OVER, 0, (BYTE)(g.s->dimOpacity * 255.0f + 0.5f), 0 };

    RECT hl;
    bool sel = Highlight(&hl);
    RECT selLocal = hl, outer, inner;
    OffsetRect(&selLocal, -m.left, -m.top);
    outer = inner = selLocal;
    InflateRect(&outer, 2, 2);   // the border sits outside the highlight, never over captured pixels
    InflateRect(&inner, 1, 1);
    RECT pill = g.readout;
    OffsetRect(&pill, -m.left, -m.top);
    wchar_t text[96];
    int textLen = sel ? ReadoutText(hl, text) : 0;
    RECT barLocal = BarExtent(&g.bar);
    OffsetRect(&barLocal, -m.left, -m.top);
    bool barHere = g.bar.monitor == index;
    bool handles = Finished();
    TbState st = { g.tool, g.colorIndex, g.customColor, g.widthPx, DocCanUndo(&g.doc), DocCanRedo(&g.doc),
                   &g.text, g.s->font };

    for (int top = c.top; top < c.bottom; top += kBand) {
        RECT b = { c.left, top, c.right, top + kBand < c.bottom ? top + kBand : c.bottom };
        int bh = b.bottom - b.top;
        // Band coordinates = client coordinates shifted by the viewport origin.
        SetViewportOrgEx(g.bandDC, 0, 0, nullptr);
        BitBlt(g.bandDC, 0, 0, cw, bh, w->frameDC, b.left, b.top, SRCCOPY);
        RECT part;
        bool inside = sel && IntersectRect(&part, &selLocal, &b) && EqualRect(&part, &b);   // nothing to dim
        if (!inside) GdiAlphaBlend(g.bandDC, 0, 0, cw, bh, g.blackDC, 0, 0, 1, 1, dim);
        SetViewportOrgEx(g.bandDC, -b.left, -b.top, nullptr);
        if (sel && !inside && IntersectRect(&part, &outer, &b)) {
            FrameRect(g.bandDC, &outer, g.darkBrush);
            FrameRect(g.bandDC, &inner, g.lightBrush);
            if (IntersectRect(&part, &selLocal, &b))
                BitBlt(g.bandDC, part.left, part.top, part.right - part.left, part.bottom - part.top, w->frameDC,
                       part.left, part.top, SRCCOPY);
        }
        // Canvas drawing works in virtual-screen pixels on the band's pixels.
        RECT vb = b;
        OffsetRect(&vb, m.left, m.top);
        SetViewportOrgEx(g.bandDC, -vb.left, -vb.top, nullptr);
        GdiFlush();
        Canvas cv;
        bool canvas = CanvasInit(&cv, g.bandBits, g.bandW, vb.left, vb.top, vb, g.bandDC, g.mask, g.maskCap);
        cv.source = &g_source;
        if (canvas && sel) {
            DrawAnnotations(&cv, hl);
            if (handles)
                for (int i = 0; i < 8; i++) {
                    POINT hp = HandlePoint(hl, i);
                    DrawHandle(&cv, hp, HandleHalfAt(hp), 0xFFFFFF);
                }
        }
        SetViewportOrgEx(g.bandDC, -b.left, -b.top, nullptr);
        if (sel && !IsRectEmpty(&pill) && IntersectRect(&part, &pill, &b)) {
            int radius = Scale(w, 8);
            HGDIOBJ ob = SelectObject(g.bandDC, g.pillBrush);
            HGDIOBJ op = SelectObject(g.bandDC, GetStockObject(NULL_PEN));
            RoundRect(g.bandDC, pill.left, pill.top, pill.right + 1, pill.bottom + 1, radius, radius);
            SelectObject(g.bandDC, op);
            SelectObject(g.bandDC, ob);
            HGDIOBJ of = SelectObject(g.bandDC, w->font);
            SetBkMode(g.bandDC, TRANSPARENT);
            SetTextColor(g.bandDC, RGB(255, 255, 255));
            int pad = Scale(w, 6);
            TextOutW(g.bandDC, pill.left + pad, pill.top + pad, text, textLen);
            SelectObject(g.bandDC, of);
        }
        if (barHere && IntersectRect(&part, &barLocal, &b)) {
            // bar_style=blur: frosted backgrounds first, on the canvas, then the bar's
            // contents with GDI. The bar draws in virtual-screen pixels.
            bool frosted = false;
            if (canvas && g.s->barStyle == BAR_BLUR) {
                GdiFlush();
                bool dark = ThemeIsDark(g.s->theme);
                int blurPx = MulDiv(40, (int)g.bar.dpi, 96);
                float r = (float)MulDiv(10, (int)g.bar.dpi, 96);
                DWORD tint = dark ? 0x000000 : 0xF7F7F8, edge = dark ? 0x3A3A3E : 0xC9C9CE;
                frosted = DrawFrost(&cv, g.bar.box, r, blurPx, tint, FrostAlpha(dark), edge);
                if (frosted && g.bar.menuOpen)
                    frosted = DrawFrost(&cv, g.bar.menu, r, blurPx, tint, FrostAlpha(dark), edge);
            }
            SetViewportOrgEx(g.bandDC, -b.left - m.left, -b.top - m.top, nullptr);
            BarDraw(&g.bar, g.bandDC, g.mode, frosted, canvas ? &cv : nullptr);
        }
        if (canvas && g.tb.visible) {
            SetViewportOrgEx(g.bandDC, -vb.left, -vb.top, nullptr);
            GdiFlush();
            TbDraw(&g.tb, &cv, &st);
        }
        SetViewportOrgEx(g.bandDC, 0, 0, nullptr);
        BitBlt(dc, b.left, b.top, cw, bh, g.bandDC, 0, 0, SRCCOPY);
    }
}

static void Paint(OverlayWindow* w)
{
    if (g.done) {   // after Finish the frames may be freed
        ValidateRect(w->hwnd, nullptr);
        return;
    }
    // Compose each invalid rectangle on its own: a moving selection edge invalidates thin
    // strips, and their bounding box could be most of the screen.
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    int kind = GetUpdateRgn(w->hwnd, rgn, FALSE);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w->hwnd, &ps);
    alignas(8) BYTE stack[sizeof(RGNDATAHEADER) + 64 * sizeof(RECT)];
    RGNDATA* rd = (RGNDATA*)stack;
    DWORD need = kind > NULLREGION ? GetRegionData(rgn, 0, nullptr) : 0;
    int index = (int)(w - g.win);
    if (need && need <= sizeof(stack) && GetRegionData(rgn, need, rd)) {
        const RECT* r = (const RECT*)rd->Buffer;
        for (DWORD i = 0; i < rd->rdh.nCount; i++) ComposeRect(w, index, dc, r[i]);
    } else {
        ComposeRect(w, index, dc, ps.rcPaint);
    }
    EndPaint(w->hwnd, &ps);
    DeleteObject(rgn);
    QueryPerformanceCounter(&t1);
    long long d = t1.QuadPart - t0.QuadPart;
    if (!g.measuring) return;
    g.paints++;
    g.paintTicks += d;
    if (d > g.paintMaxTicks) g.paintMaxTicks = d;
}

// ---- state changes ----

struct Snapshot {
    bool shown;
    RECT hl, readout, bar, tb;
    int barMonitor;
    int ring;             // border width to repaint around hl: the border, or the handles
};

static Snapshot Take()
{
    Snapshot s = {};
    s.shown = Highlight(&s.hl);
    if (!s.shown) SetRectEmpty(&s.hl);
    s.readout = g.readout;
    s.bar = BarExtent(&g.bar);
    s.tb = TbExtent(&g.tb);
    s.barMonitor = g.bar.monitor;
    s.ring = Finished() ? g.handleHalf + 3 : 2;
    return s;
}

static void AddRect(HRGN all, HRGN tmp, const RECT& r)
{
    if (IsRectEmpty(&r)) return;
    SetRectRgn(tmp, r.left, r.top, r.right, r.bottom);
    CombineRgn(all, all, tmp, RGN_OR);
}

// Invalidates what differs between two snapshots: the area between the two highlights,
// both borders, both readout boxes, and the bar when it changed.
static void InvalidateChange(const Snapshot& a, const Snapshot& b, int flags)
{
    HRGN all = CreateRectRgn(0, 0, 0, 0), t1 = CreateRectRgn(0, 0, 0, 0), t2 = CreateRectRgn(0, 0, 0, 0);
    SetRectRgn(t1, a.hl.left, a.hl.top, a.hl.right, a.hl.bottom);
    SetRectRgn(t2, b.hl.left, b.hl.top, b.hl.right, b.hl.bottom);
    CombineRgn(all, t1, t2, RGN_XOR);
    const Snapshot* both[2] = { &a, &b };
    for (const Snapshot* s : both) {
        if (s->shown) {
            const RECT& r = s->hl;
            int k = s->ring;
            SetRectRgn(t1, r.left - k, r.top - k, r.right + k, r.bottom + k);
            if (r.right - r.left > 2 * k && r.bottom - r.top > 2 * k) {
                SetRectRgn(t2, r.left + k, r.top + k, r.right - k, r.bottom - k);
                CombineRgn(t1, t1, t2, RGN_DIFF);
            }
            CombineRgn(all, all, t1, RGN_OR);
        }
        AddRect(all, t1, s->readout);
        if (flags & CH_BAR) AddRect(all, t1, s->bar);
        if (flags & CH_TB) AddRect(all, t1, s->tb);
    }
    if (!IsRectEmpty(&g.dirty)) {
        AddRect(all, t1, g.dirty);
        SetRectEmpty(&g.dirty);
    }
    for (int i = 0; i < g.count; i++) {
        const RECT& m = g.frames[i].rc;
        SetRectRgn(t1, m.left, m.top, m.right, m.bottom);
        if (CombineRgn(t2, all, t1, RGN_AND) > NULLREGION) {
            OffsetRgn(t2, -m.left, -m.top);
            InvalidateRgn(g.win[i].hwnd, t2, FALSE);
        }
    }
    DeleteObject(t1);
    DeleteObject(t2);
    DeleteObject(all);
}

static void LogToolbar()
{
    if (!g.tb.visible) return;
    wchar_t line[1024];
    int n = wsprintfW(line, L"toolbar: monitor %d, box %d,%d,%d,%d, items", g.tb.monitor + 1, g.tb.box.left,
                      g.tb.box.top, g.tb.box.right, g.tb.box.bottom);
    for (int i = 0; i < g.tb.count && n < 960; i++) {
        const RECT& r = g.tb.items[i];
        n += wsprintfW(line + n, L" %d=%d,%d", g.tb.ids[i], (r.left + r.right) / 2, (r.top + r.bottom) / 2);
    }
    LogDebug(L"%s", line);
}

// The open popover and its parts, for the smoke test.
static void LogPop()
{
    const Toolbar& t = g.tb;
    if (t.pop == POP_NONE) return;
    const RECT& b = t.popBox;
    if (t.pop == POP_COLOR)
        LogDebug(L"popover: color, box %d,%d,%d,%d, sv %d,%d,%d,%d, hue %d,%d,%d,%d", b.left, b.top, b.right, b.bottom,
                 t.popSv.left, t.popSv.top, t.popSv.right, t.popSv.bottom, t.popHue.left, t.popHue.top, t.popHue.right,
                 t.popHue.bottom);
    else
        LogDebug(L"popover: width, box %d,%d,%d,%d, track %d,%d,%d", b.left, b.top, b.right, b.bottom, t.popTrack.left,
                 t.popTrack.right, t.popTrack.top);
}

// The toolbar follows the selection; it is hidden while a selection is drawn or resized.
// The text format bar shows with the Text tool, while typing, and for a picked text.
static void UpdateToolbar()
{
    bool show = Finished() && g.grab != GRAB_HANDLE;
    if (show != g.tbShown || (show && !EqualRect(&g.tbSel, &g.sel))) {
        g.tbShown = show;
        g.tbSel = g.sel;
        TbPlace(&g.tb, show, g.sel, g.frames, g.count);
        LogToolbar();
    }
    bool pickedText = g.picked >= 0 && g.picked < g.doc.count && g.doc.shapes[g.picked].tool == TOOL_TEXT;
    TbShowText(&g.tb, show && (g.tool == TOOL_TEXT || g.editingText || pickedText));
}

// Applies a state change made by f and repaints what it changed: the highlight and its
// border, the readout, g.dirty (annotations), and with flags the mode bar or the toolbar.
template <class F> static void Change(int flags, F f)
{
    Snapshot before = Take();
    f();
    UpdateToolbar();
    g.readout = ReadoutBox();
    Snapshot after = Take();
    if (after.barMonitor != before.barMonitor) flags |= CH_BAR;
    if (!EqualRect(&after.tb, &before.tb)) flags |= CH_TB;
    InvalidateChange(before, after, flags);
}

static void SetCorner(POINT p)
{
    g.corner = p;
    g.sel.left = p.x < g.anchor.x ? p.x : g.anchor.x;
    g.sel.top = p.y < g.anchor.y ? p.y : g.anchor.y;
    g.sel.right = (p.x > g.anchor.x ? p.x : g.anchor.x) + 1;   // both end pixels are inside
    g.sel.bottom = (p.y > g.anchor.y ? p.y : g.anchor.y) + 1;
}

// Selects a finished rectangle (a window or a monitor). The readout goes to its lower right.
static void SelectRect(const RECT& r)
{
    g.sel = r;
    g.hasSel = true;
    g.corner.x = r.right - 1;
    g.corner.y = r.bottom - 1;
}

static void ClearSelection()
{
    g.hasSel = false;
    g.dragging = false;
    g.pressed = false;
}

static void LogBar()
{
    const ModeBar& b = g.bar;
    LogDebug(L"modebar: monitor %d, region %d,%d,%d,%d, window %d,%d,%d,%d, fullscreen %d,%d,%d,%d, arrow %d,%d,%d,%d",
             b.monitor + 1, b.seg[0].left, b.seg[0].top, b.seg[0].right, b.seg[0].bottom, b.seg[1].left, b.seg[1].top,
             b.seg[1].right, b.seg[1].bottom, b.seg[2].left, b.seg[2].top, b.seg[2].right, b.seg[2].bottom,
             b.seg[3].left, b.seg[3].top, b.seg[3].right, b.seg[3].bottom);
}

static void PlaceBar(int monitor)
{
    BarPlace(&g.bar, g.bandDC, g.frames, g.count, monitor);
    LogBar();
}

// ---- annotation ----

// from: index of the changed shape, g.doc.count for the live one. Blurs below it do not show it.
static void DirtyRect(const RECT& r, int from = 0)
{
    UnionRect(&g.dirty, &g.dirty, &r);
    // A blur shows the shapes under it, and its effect spreads past their edges. A change
    // that touches a blur repaints the whole blur.
    for (bool grew = true; grew;) {
        grew = false;
        for (int i = from; i <= g.doc.count; i++) {
            const Shape* s = i < g.doc.count ? &g.doc.shapes[i] : g.liveActive ? &g.live : nullptr;
            RECT t, u;
            if (!s || s->tool != TOOL_BLUR || !IntersectRect(&t, &s->bounds, &g.dirty)) continue;
            UnionRect(&u, &g.dirty, &s->bounds);
            if (!EqualRect(&u, &g.dirty)) {
                g.dirty = u;
                grew = true;
            }
        }
    }
}

// A shape plus the room for its Select decoration (outline and handles).
static void DirtyShape(const Shape* s)
{
    RECT r = s->bounds;
    InflateRect(&r, g.handleHalf + 3, g.handleHalf + 3);
    DirtyRect(r, s == &g.live ? g.doc.count : (int)(s - g.doc.shapes));
}

static void Unpick()
{
    if (g.picked >= 0 && g.picked < g.doc.count) DirtyShape(&g.doc.shapes[g.picked]);
    g.picked = -1;
}

static void CommitText()
{
    if (!g.editingText) return;
    DirtyShape(&g.live);
    g.editingText = false;
    g.liveActive = false;
    if (g.live.len > 0) {
        if (!DocAdd(&g.doc, &g.live)) LogError(L"out of memory, text dropped");
    } else {
        ShapeFree(&g.live);
    }
}

static void DiscardLive()
{
    if (g.liveActive) DirtyShape(&g.live);
    ShapeFree(&g.live);
    g.liveActive = false;
    g.editingText = false;
}

static UINT DpiAt(POINT p)
{
    int mi = MonitorIndexAt(p);
    return mi < 0 ? 96 : g.frames[mi].dpi;
}

// Widths and the font size are in pixels at 100% scaling; a 125% monitor gets 25% more.
static int StrokeWidth(POINT p)
{
    int w = MulDiv(g.widthPx, (int)DpiAt(p), 96);
    return w < 1 ? 1 : w;
}

static int FontPx(POINT p)
{
    return MulDiv(g.text.size, (int)DpiAt(p), 96);
}

static void SetTool(int tool)
{
    CommitText();
    if (tool != TOOL_SELECT) Unpick();
    g.tool = tool;
}

static DWORD CurrentColor()
{
    return g.colorIndex < g.s->paletteCount ? g.s->palette[g.colorIndex] : g.customColor;
}

// The text being typed or the picked shape: what the toolbar color and width apply to.
static Shape* StyleTarget()
{
    if (g.editingText) return &g.live;
    return g.picked >= 0 && g.picked < g.doc.count ? &g.doc.shapes[g.picked] : nullptr;
}

static void ApplyStyle(Shape* sh, bool color, bool width)
{
    DirtyShape(sh);
    if (color) sh->color = CurrentColor();
    if (width && sh->tool != TOOL_TEXT && sh->tool != TOOL_BLUR && sh->count > 0) sh->width = StrokeWidth(sh->pts[0]);
    ShapeUpdate(sh);
    DirtyShape(sh);
}

// Applies the toolbar color or width to the style target, as one undo step.
static void Restyle(bool color, bool width)
{
    Shape* sh = StyleTarget();
    if (!sh) return;
    Shape before = {};
    if (!g.editingText && !ShapeCopy(&before, sh)) return;
    ApplyStyle(sh, color, width);
    if (!g.editingText) DocModify(&g.doc, g.picked, &before);
}

// Gives a text shape the format bar's font, size, bold, italic and underline.
static void ApplyText(Shape* sh)
{
    DirtyShape(sh);
    lstrcpynW(sh->face, g.text.face, LF_FACESIZE);
    sh->bold = g.text.bold;
    sh->italic = g.text.italic;
    sh->underline = g.text.underline;
    if (sh->count > 0) sh->fontPx = FontPx(sh->pts[0]);
    ShapeUpdate(sh);
    DirtyShape(sh);
}

// Applies the format bar to the text being typed or the picked text, as one undo step.
static void RestyleText()
{
    Shape* sh = StyleTarget();
    if (!sh || sh->tool != TOOL_TEXT) return;
    Shape before = {};
    if (!g.editingText && !ShapeCopy(&before, sh)) return;
    ApplyText(sh);
    if (!g.editingText) DocModify(&g.doc, g.picked, &before);
}

// A row of the open font or size list becomes the format bar's value.
static void PickRow(int row)
{
    if (g.tb.pop == POP_FONT) {
        const wchar_t* face = TbFontAt(row);
        if (!*face) return;
        lstrcpynW(g.text.face, face, LF_FACESIZE);
    } else if (g.tb.pop == POP_SIZE) {
        int size = TbSizeAt(row);
        if (size <= 0) return;
        g.text.size = size;
    } else {
        return;
    }
    RestyleText();
}

static bool ListOpen()
{
    return g.tb.pop == POP_FONT || g.tb.pop == POP_SIZE;
}

static void Undo(bool redo)
{
    CommitText();
    Unpick();
    RECT d = {};
    if (redo ? DocRedo(&g.doc, &d) : DocUndo(&g.doc, &d)) {
        InflateRect(&d, 2, 2);
        DirtyRect(d);
    }
}

static void DeletePicked()
{
    int i = g.picked;
    if (i < 0 || i >= g.doc.count) return;
    Unpick();
    DocDelete(&g.doc, i);
}

static void SetMode(int mode)
{
    g.mode = mode;
    ClearSelection();
    BarCloseMenu(&g.bar);
    Unpick();
}

static void Finish(OverlayAction a)
{
    if (g.done) return;
    if (a != OVERLAY_CANCEL) CommitText();
    if (g.grab == GRAB_DRAW) DiscardLive();   // a shape still being dragged is not part of the result
    g.grab = GRAB_NONE;
    g.action = a;
    g.done = true;
    // Hand the foreground back to the window the user was in before hiding. Hiding the
    // foreground window otherwise lets Windows pick the next one, which can be the taskbar
    // for a moment, and the taskbar then flickers.
    if (g.prevForeground && IsWindow(g.prevForeground) && IsWindowVisible(g.prevForeground))
        SetForegroundWindow(g.prevForeground);
    // No WM_QUIT: a message box shown later on this thread would close at once.
    for (int i = 0; i < g.count; i++) ShowWindow(g.win[i].hwnd, SW_HIDE);
}

static void FillResult(OverlayResult* out);

// Ends the overlay with action a, or for Save As and a Copy that keeps the overlay open,
// runs the export now and closes only when it says so.
static void Act(OverlayAction a)
{
    if (g.done || g.exporting) return;
    bool inline_ = g.exportNow && (a == OVERLAY_SAVE_AS || (a == OVERLAY_COPY && !g.s->closeAfterCopy));
    if (!inline_) {
        Finish(a);
        return;
    }
    if (GetCapture()) ReleaseCapture();
    Change(CH_TB, [] {
        CommitText();
        if (g.grab == GRAB_DRAW) DiscardLive();
        g.grab = GRAB_NONE;
        g.pressed = false;
        g.dragging = false;
        TbClosePop(&g.tb);
    });
    OverlayResult now;
    FillResult(&now);
    // The Save As dialog is modal to one window; the others are disabled too so no click
    // reaches them. Disabling drops the keyboard focus, which is given back below.
    bool dialog = a == OVERLAY_SAVE_AS;
    HWND focus = GetFocus();
    g.exporting = true;
    if (dialog)
        for (int i = 0; i < g.count; i++) EnableWindow(g.win[i].hwnd, FALSE);
    bool close = g.exportNow(a, &now, g.exportCtx);
    if (dialog)
        for (int i = 0; i < g.count; i++) EnableWindow(g.win[i].hwnd, TRUE);
    g.exporting = false;
    if (close) {
        Finish(OVERLAY_DONE);
        return;
    }
    if (!focus) {
        POINT c = { (g.sel.left + g.sel.right) / 2, (g.sel.top + g.sel.bottom) / 2 };
        focus = OverlayWindowAt(c);
    }
    SetForegroundWindow(focus);
    SetFocus(focus);
}

// ---- input ----

// A click on the bar or its dropdown. Returns false if p is not on the bar.
static bool BarClick(POINT p)
{
    int hit = BarHitTest(&g.bar, p);
    if (hit == BAR_NONE) return false;
    Change(CH_BAR, [&] {
        if (hit == BAR_REGION) SetMode(MODE_REGION);
        else if (hit == BAR_WINDOW) SetMode(MODE_WINDOW);
        else if (hit == BAR_FULLSCREEN) {
            SetMode(MODE_FULLSCREEN);
            // The Fullscreen button takes the default target at once; "current" is the
            // monitor the bar is on, where the cursor is.
            SelectRect(g.s->fullscreenDefaultTarget == FS_ALL ? g.bounds : g.frames[g.bar.monitor].rc);
        } else if (hit == BAR_ARROW) {
            if (g.bar.menuOpen) {
                BarCloseMenu(&g.bar);
            } else {
                BarOpenMenu(&g.bar, g.bandDC, g.frames, g.count);
                LogDebug(L"modemenu: %d items, left %d, right %d, first top %d, item height %d", g.bar.itemCount,
                         g.bar.items[0].left, g.bar.items[0].right, g.bar.items[0].top,
                         g.bar.items[0].bottom - g.bar.items[0].top);
            }
        } else if (hit >= BAR_ITEM) {
            int item = hit - BAR_ITEM;
            SetMode(MODE_FULLSCREEN);
            if (item == 0) SelectRect(g.frames[g.bar.monitor].rc);
            else if (item <= g.count) SelectRect(g.frames[item - 1].rc);
            else SelectRect(g.bounds);
        }
        g.bar.hover = BarHitTest(&g.bar, p);
    });
    return true;
}

// A click on the toolbar. Returns false if p is not on it.
static bool ToolbarClick(POINT p)
{
    if (!TbContains(&g.tb, p)) return false;
    int hit = TbHitTest(&g.tb, p);
    if (hit == TB_SAVE) Act(OVERLAY_SAVE);
    else if (hit == TB_CONFIRM) Finish(OVERLAY_CONFIRM);
    else if (hit == TB_CANCEL) Finish(OVERLAY_CANCEL);
    else if (hit != TB_NONE) {
        Change(CH_TB, [&] {
            int pop = g.tb.pop;
            TbClosePop(&g.tb);   // any button closes the open popover; its own button toggles it
            if (hit >= TB_TOOL && hit < TB_COLOR) {
                SetTool(hit - TB_TOOL);
            } else if (hit == TB_CUSTOM) {
                if (g.colorIndex != g.s->paletteCount) {
                    g.colorIndex = g.s->paletteCount;
                    Restyle(true, false);
                }
                if (pop != POP_COLOR) TbOpenPop(&g.tb, POP_COLOR, g.customColor);
                LogPop();
            } else if (hit >= TB_COLOR && hit < TB_WIDTH) {
                g.colorIndex = hit - TB_COLOR;
                Restyle(true, false);
            } else if (hit == TB_WIDTH) {
                if (pop != POP_WIDTH) TbOpenPop(&g.tb, POP_WIDTH, 0);
                LogPop();
            } else if (hit == TB_FONT || hit == TB_FONT_SIZE) {
                int kind = hit == TB_FONT ? POP_FONT : POP_SIZE;
                if (pop != kind) {
                    TbOpenList(&g.tb, kind, g.text.face[0] ? g.text.face : g.s->font, g.text.size);
                    g.typeLen = 0;
                    if (g.tb.pop != kind) LogError(L"the installed fonts could not be read");
                }
            } else if (hit == TB_BOLD) {
                g.text.bold = !g.text.bold;
                RestyleText();
            } else if (hit == TB_ITALIC) {
                g.text.italic = !g.text.italic;
                RestyleText();
            } else if (hit == TB_UNDERLINE) {
                g.text.underline = !g.text.underline;
                RestyleText();
            } else if (hit == TB_UNDO) {
                Undo(false);
            } else if (hit == TB_REDO) {
                Undo(true);
            }
        });
    }
    return true;   // the toolbar's own padding swallows the click too
}

// Selection handle under p, -1 if none. The whole border is grabbable: a band along each
// edge (10 px outside, 5 px inside, at 100% scaling) resizes that edge, and a larger box at
// each corner (12 px inside) resizes both. Corners win over edges. The inside part stays
// thin so drawing near the border still draws.
static int SelHandleAt(POINT p)
{
    if (!Finished()) return -1;
    int mi = MonitorIndexAt(p);
    int dpi = mi < 0 ? 96 : (int)g.frames[mi].dpi;
    int out = MulDiv(10, dpi, 96), in = MulDiv(5, dpi, 96), corner = MulDiv(12, dpi, 96);
    const RECT& r = g.sel;
    // Small selections: the inside reach never passes the middle, so both edges stay reachable.
    int w = r.right - r.left, h = r.bottom - r.top;
    int inX = in < w / 3 ? in : w / 3, inY = in < h / 3 ? in : h / 3;
    int cX = corner < w / 3 ? corner : w / 3, cY = corner < h / 3 ? corner : h / 3;
    if (p.x < r.left - out || p.x >= r.right + out || p.y < r.top - out || p.y >= r.bottom + out) return -1;
    bool cl = p.x < r.left + cX, cr = p.x >= r.right - cX, ct = p.y < r.top + cY, cb = p.y >= r.bottom - cY;
    bool nearL = p.x < r.left + inX, nearR = p.x >= r.right - inX;
    bool nearT = p.y < r.top + inY, nearB = p.y >= r.bottom - inY;
    // A corner needs the point near both of its edges, within the larger corner reach.
    if ((nearL || nearT) && cl && ct) return 0;
    if ((nearR || nearT) && cr && ct) return 2;
    if ((nearR || nearB) && cr && cb) return 4;
    if ((nearL || nearB) && cl && cb) return 6;
    if (nearT) return 1;
    if (nearR) return 3;
    if (nearB) return 5;
    if (nearL) return 7;
    return -1;
}

static int ShapeHandleAt(POINT p)
{
    if (g.picked < 0 || g.picked >= g.doc.count) return -1;
    const Shape* sh = &g.doc.shapes[g.picked];
    const ITool* t = ToolById(sh->tool);
    POINT hp[kMaxHandles];
    int n = t ? t->Handles(sh, hp) : 0;
    for (int i = 0; i < n; i++) {
        int d = HandleHalfAt(hp[i]) + 2;
        if (p.x >= hp[i].x - d && p.x <= hp[i].x + d && p.y >= hp[i].y - d && p.y <= hp[i].y + d) return i;
    }
    return -1;
}

// A blur reads only inside the selection, so its pixels near a moved edge change too.
static void DirtyBlurs()
{
    for (int i = 0; i < g.doc.count; i++)
        if (g.doc.shapes[i].tool == TOOL_BLUR) DirtyRect(g.doc.shapes[i].bounds);
}

// The new selection while handle g.handle is dragged to p. The opposite edges stay put; the
// rectangle flips when the cursor crosses them.
static void ResizeSelection(POINT p)
{
    static const bool kL[8] = { 1, 0, 0, 0, 0, 0, 1, 1 }, kR[8] = { 0, 0, 1, 1, 1, 0, 0, 0 };
    static const bool kT[8] = { 1, 1, 1, 0, 0, 0, 0, 0 }, kB[8] = { 0, 0, 0, 0, 1, 1, 1, 0 };
    const RECT& f = g.fixedSel;
    int x0 = f.left, x1 = f.right - 1, y0 = f.top, y1 = f.bottom - 1;
    int h = g.handle;
    // Handles sit one pixel outside the selection; the edge pixel is one step inward.
    int hx = p.x - g.grabDelta.x, hy = p.y - g.grabDelta.y;
    if (kL[h]) x0 = hx + 1;
    if (kR[h]) x1 = hx - 1;
    if (kT[h]) y0 = hy + 1;
    if (kB[h]) y1 = hy - 1;
    RECT old = g.sel;
    SetRect(&g.sel, x0 < x1 ? x0 : x1, y0 < y1 ? y0 : y1, (x0 > x1 ? x0 : x1) + 1, (y0 > y1 ? y0 : y1) + 1);
    g.corner = p;
    if (!EqualRect(&old, &g.sel)) DirtyBlurs();
}

// Arrow keys: moves the selection, or with resize its right and bottom edges. Stops at the
// desktop's edges and at one pixel.
static void NudgeSelection(int dx, int dy, bool resize)
{
    RECT r = g.sel;
    if (resize) {
        r.right += dx;
        r.bottom += dy;
    } else {
        OffsetRect(&r, dx, dy);
    }
    RECT t;
    if (!IntersectRect(&t, &r, &g.bounds) || !EqualRect(&t, &r)) return;
    Change(CH_BAR, [&] {
        g.sel = r;
        g.mode = MODE_REGION;   // as after a handle drag
        DirtyBlurs();
    });
}

// A press inside a finished selection: draw, type, or pick a shape.
static void AnnotateDown(HWND hwnd, POINT p)
{
    if (g.tool == TOOL_SELECT) {
        int h = ShapeHandleAt(p);
        Change(0, [&] {
            if (h >= 0 && ShapeCopy(&g.pickedBefore, &g.doc.shapes[g.picked])) {
                g.grab = GRAB_SHAPE_HANDLE;
                g.handle = h;
                return;
            }
            int i = DocHitTest(&g.doc, p, HandleHalfAt(p) + 2);
            Unpick();
            if (i < 0) return;
            g.picked = i;
            DirtyShape(&g.doc.shapes[i]);
            if (ShapeCopy(&g.pickedBefore, &g.doc.shapes[i])) {
                g.grab = GRAB_MOVE;
                g.last = p;
            }
        });
        if (g.grab != GRAB_NONE) SetCapture(hwnd);
        return;
    }
    const ITool* t = ToolById(g.tool);
    if (!t) return;
    Change(0, [&] {
        Unpick();
        ZeroMemory(&g.live, sizeof(g.live));
        g.live.tool = g.tool;
        g.live.color = CurrentColor();
        g.live.width = StrokeWidth(p);
        g.live.fontPx = FontPx(p);
        lstrcpynW(g.live.face, g.text.face, LF_FACESIZE);
        g.live.bold = g.text.bold;
        g.live.italic = g.text.italic;
        g.live.underline = g.text.underline;
        g.live.filled = g.s->rectangleFilled;
        if (g.tool == TOOL_BLUR) {   // width is the block size or radius, scaled like the stroke widths
            g.live.width = MulDiv(g.s->blurStrength, (int)DpiAt(p), 96);
            if (g.live.width < 1) g.live.width = 1;
            g.live.effect = g.s->blurMode;
        }
        t->Begin(&g.live, p);
        ShapeUpdate(&g.live);
        g.liveActive = g.live.count > 0;
        if (!g.liveActive) return;   // out of memory
        DirtyShape(&g.live);
        if (t->TakesText()) g.editingText = true;
        else g.grab = GRAB_DRAW;
    });
    if (g.grab == GRAB_DRAW) SetCapture(hwnd);
}

// Moves the color picker or the thickness slider to p and restyles the style target,
// without an undo step: GrabUp records the whole drag as one.
static void PopDrag(POINT p)
{
    DWORD color = g.customColor;
    int width = g.widthPx;
    if (g.popPart == POPHIT_SCROLL) {   // a list's scroll bar: no style changes
        TbPopDrag(&g.tb, g.popPart, p, &color, &width);
        return;
    }
    bool isColor = g.popPart != POPHIT_TRACK;
    TbPopDrag(&g.tb, g.popPart, p, &color, &width);   // repaints even when only the hue marker moved
    bool changed = color != g.customColor || width != g.widthPx || (isColor && g.colorIndex != g.s->paletteCount);
    g.customColor = color;
    g.widthPx = width;
    if (isColor) g.colorIndex = g.s->paletteCount;
    Shape* sh = StyleTarget();
    if (changed && sh) ApplyStyle(sh, isColor, !isColor);
}

static void GrabMove(POINT p)
{
    if (g.grab == GRAB_POP) {
        Change(CH_TB, [&] { PopDrag(p); });
    } else if (g.grab == GRAB_HANDLE) {
        if (p.x != g.corner.x || p.y != g.corner.y) Change(0, [&] { ResizeSelection(p); });
    } else if (g.grab == GRAB_DRAW) {
        Change(0, [&] {
            const ITool* t = ToolById(g.live.tool);
            bool square = g.live.tool == TOOL_RECTANGLE;
            if ((square || g.live.tool == TOOL_ARROW) && GetKeyState(VK_SHIFT) < 0) p = SnapPoint(g.live.pts[0], p, square);
            if (g.live.tool == TOOL_PEN) {
                // A pen stroke only grows at its end: repaint the new segment, not the whole stroke.
                t->Drag(&g.live, p);
                ShapeUpdate(&g.live);
                if (g.live.count >= 2) DirtyRect(InflatedBox(&g.live.pts[g.live.count - 2], 2, g.live.width / 2 + 2),
                                                  g.doc.count);
            } else {
                DirtyShape(&g.live);
                t->Drag(&g.live, p);
                ShapeUpdate(&g.live);
                DirtyShape(&g.live);
            }
        });
    } else if (g.grab == GRAB_MOVE || g.grab == GRAB_SHAPE_HANDLE) {
        Shape* sh = &g.doc.shapes[g.picked];
        int dx = p.x - g.last.x, dy = p.y - g.last.y;
        if (g.grab == GRAB_MOVE && !dx && !dy) return;
        Change(0, [&] {
            DirtyShape(sh);
            if (g.grab == GRAB_MOVE) {
                ShapeOffset(sh, dx, dy);
                g.last = p;
            } else {
                ToolById(sh->tool)->MoveHandle(sh, g.handle, p);
                ShapeUpdate(sh);
            }
            DirtyShape(sh);
        });
    }
}

static bool SamePoints(const Shape* a, const Shape* b)
{
    return a->count == b->count && memcmp(a->pts, b->pts, a->count * sizeof(POINT)) == 0;
}

static void GrabUp(POINT p)
{
    int grab = g.grab;
    GrabMove(p);
    Change(CH_TB | (grab == GRAB_HANDLE ? CH_BAR : 0), [&] {
        g.grab = GRAB_NONE;
        if (grab == GRAB_HANDLE) {
            // A resized window or monitor selection is a region now ({mode} in file names).
            if (!EqualRect(&g.sel, &g.fixedSel)) g.mode = MODE_REGION;
        } else if (grab == GRAB_DRAW) {
            const ITool* t = ToolById(g.live.tool);
            DirtyShape(&g.live);
            bool keep = t->End(&g.live);
            ShapeUpdate(&g.live);
            DirtyShape(&g.live);
            g.liveActive = false;
            if (!keep) ShapeFree(&g.live);
            else if (!DocAdd(&g.doc, &g.live)) LogError(L"out of memory, shape dropped");
        } else if (grab == GRAB_MOVE || grab == GRAB_SHAPE_HANDLE) {
            if (SamePoints(&g.doc.shapes[g.picked], &g.pickedBefore)) ShapeFree(&g.pickedBefore);
            else DocModify(&g.doc, g.picked, &g.pickedBefore);
        } else if (grab == GRAB_POP && g.popRecord) {
            g.popRecord = false;
            const Shape* sh = &g.doc.shapes[g.picked];
            if (sh->color == g.pickedBefore.color && sh->width == g.pickedBefore.width) ShapeFree(&g.pickedBefore);
            else DocModify(&g.doc, g.picked, &g.pickedBefore);
        }
    });
}

static void OnMouseDown(HWND hwnd, POINT p)
{
    g.cursor = p;
    if (g.tb.pop != POP_NONE) {
        int part = TbPopHit(&g.tb, p);
        if (part == POPHIT_BACK) return;
        if (part >= POPHIT_ROW) {   // a font or size: pick it and close the list
            Change(CH_TB, [&] {
                PickRow(part - POPHIT_ROW);
                TbClosePop(&g.tb);
            });
            return;
        }
        if (part > POPHIT_BACK) {
            SetCapture(hwnd);
            Change(CH_TB, [&] {
                g.grab = GRAB_POP;
                g.popPart = part;
                g.popRecord = part != POPHIT_SCROLL && !g.editingText && g.picked >= 0 &&
                              ShapeCopy(&g.pickedBefore, &g.doc.shapes[g.picked]);
                PopDrag(p);
            });
            return;
        }
        if (!TbContains(&g.tb, p)) {   // a click outside the popover only closes it
            Change(CH_TB, [] { TbClosePop(&g.tb); });
            return;
        }
    }
    if (ToolbarClick(p)) return;
    if (g.editingText) {   // a click anywhere else commits the text
        Change(CH_TB, [] { CommitText(); });
        if (!OverBar(p)) return;
    }
    if (BarClick(p)) return;
    if (g.bar.menuOpen) {   // a click outside the open dropdown only closes it
        Change(CH_BAR, [] { BarCloseMenu(&g.bar); });
        return;
    }
    int h = SelHandleAt(p);
    if (h >= 0) {
        SetCapture(hwnd);
        Change(0, [&] {
            Unpick();
            g.grab = GRAB_HANDLE;
            g.handle = h;
            g.fixedSel = g.sel;
            POINT hp = HandlePoint(g.sel, h);
            g.grabDelta = POINT{ p.x - hp.x, p.y - hp.y };
            g.corner = p;
        });
        return;
    }
    if (Finished() && PtInRect(&g.sel, p)) {
        AnnotateDown(hwnd, p);
        return;
    }
    SetCapture(hwnd);
    Change(0, [&] {
        Unpick();
        g.pressed = true;
        g.dragging = false;
        g.anchor = p;
        g.corner = p;
        if (g.mode == MODE_REGION) {   // region shows the selection from the first pixel
            g.hasSel = false;
            g.dragging = true;
            SetCorner(p);
        }
    });
}

static void OnMouseMove(POINT p)
{
    if (g.grab != GRAB_NONE) {
        GrabMove(p);
        g.cursor = p;
        return;
    }
    POINT old = g.cursor;
    if (g.pressed) {
        g.cursor = p;
        int dx = p.x - g.anchor.x, dy = p.y - g.anchor.y;
        bool moved = dx > kDragThreshold || dx < -kDragThreshold || dy > kDragThreshold || dy < -kDragThreshold;
        if (!g.dragging && moved) {
            // A drag in Window or Fullscreen mode selects a region instead.
            Change(CH_BAR, [&] {
                g.mode = MODE_REGION;
                g.hasSel = false;
                g.dragging = true;
                SetCorner(p);
            });
        } else if (g.dragging && (p.x != g.corner.x || p.y != g.corner.y)) {
            Change(0, [&] { SetCorner(p); });
        }
        return;
    }
    if (ListOpen()) {   // the row under the cursor in an open font or size list
        int part = TbPopHit(&g.tb, p);
        int row = part >= POPHIT_ROW ? part - POPHIT_ROW : -1;
        if (row != g.tb.listHover) Change(CH_TB, [&] { g.tb.listHover = row; });
    }
    // Hover: bar segments, toolbar items, the window or monitor under the cursor, and the
    // bar following the cursor to another monitor.
    int hover = BarHitTest(&g.bar, p);
    int tbHover = TbHitTest(&g.tb, p);
    int mon = MonitorIndexAt(p);
    bool moveBar = mon >= 0 && mon != g.bar.monitor && !g.bar.menuOpen;
    RECT before, after;
    g.cursor = old;
    bool hadHl = Highlight(&before);
    g.cursor = p;
    bool hasHl = Highlight(&after);
    bool hlChanged = hadHl != hasHl || (hasHl && !EqualRect(&before, &after));
    bool readoutMoves = hasHl && !g.hasSel && g.s->showDimensions;
    bool tbChanged = tbHover != g.tb.hover;
    g.cursor = old;   // the snapshot before the change must see the old cursor
    if (hover != g.bar.hover || moveBar || hlChanged || readoutMoves || tbChanged) {
        int flags = (hover != g.bar.hover || moveBar ? CH_BAR : 0) | (tbChanged ? CH_TB : 0);
        Change(flags, [&] {
            g.cursor = p;
            g.bar.hover = hover;
            if (moveBar) {
                PlaceBar(mon);
                g.bar.hover = BarHitTest(&g.bar, p);
            }
            if (tbChanged) TbSetHover(&g.tb, tbHover, g.bandDC);
        });
    }
    g.cursor = p;
}

static void OnMouseUp(POINT p)
{
    if (g.grab != GRAB_NONE) {
        GrabUp(p);
        return;
    }
    if (!g.pressed) return;
    Change(0, [&] {
        bool wasDrag = g.dragging;
        g.pressed = false;
        g.dragging = false;
        if (wasDrag) {
            SetCorner(p);
            int dx = p.x - g.anchor.x, dy = p.y - g.anchor.y;
            g.hasSel = dx > kDragThreshold || dx < -kDragThreshold || dy > kDragThreshold || dy < -kDragThreshold;
        } else if (g.mode == MODE_WINDOW) {
            int i = WindowsHitTest(g.windows, g.windowCount, p);
            if (i >= 0) SelectRect(g.windows[i].rc);
            else g.hasSel = false;
        } else if (g.mode == MODE_FULLSCREEN) {
            SelectRect(FullscreenTarget(p));
        } else {
            g.hasSel = false;
        }
    });
}

static void OnChar(wchar_t ch)
{
    if (ch == L'\r' && g.eatReturn) {
        g.eatReturn = false;
        return;
    }
    g.eatReturn = false;
    if (ListOpen()) {   // typing in an open list jumps to the first row that starts with it
        DWORD now = GetTickCount();
        if (now - g.typeTick > 1000) g.typeLen = 0;
        g.typeTick = now;
        if (ch == L'\b') {
            if (g.typeLen > 0) g.typeLen--;
        } else if (ch >= 0x20 && ch != 0x7F && g.typeLen < LF_FACESIZE - 1) {
            g.typeAhead[g.typeLen++] = ch;
        }
        g.typeAhead[g.typeLen] = 0;
        Change(CH_TB, [] { TbListFind(&g.tb, g.typeAhead); });
        return;
    }
    if (!g.editingText) return;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    Change(CH_TB, [&] {
        DirtyShape(&g.live);
        if (ch == L'\r' && !shift) {
            CommitText();
            return;
        }
        if (ch == L'\r') ShapeAppendText(&g.live, L"\n", 1);
        else if (ch == L'\b') ShapeBackspace(&g.live);
        else if (ch >= 0x20 && ch != 0x7F) ShapeAppendText(&g.live, &ch, 1);
        ShapeUpdate(&g.live);
        DirtyShape(&g.live);
    });
}

static void OnKey(WPARAM vk)
{
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    if (ListOpen()) {   // an open font or size list takes Esc, the arrows and Enter
        if (vk == VK_ESCAPE) {
            Change(CH_TB, [] { TbClosePop(&g.tb); });
            return;
        }
        if (vk == VK_UP || vk == VK_DOWN || vk == VK_PRIOR || vk == VK_NEXT) {
            int page = g.tb.rowsShown;
            int step = vk == VK_UP ? -1 : vk == VK_DOWN ? 1 : vk == VK_PRIOR ? -page : page;
            int from = g.tb.listSel >= 0 ? g.tb.listSel : g.tb.listScroll - (step > 0 ? 1 : 0);
            Change(CH_TB, [&] { TbListSelect(&g.tb, from + step); });
            return;
        }
        if (vk == VK_RETURN) {
            g.eatReturn = true;
            Change(CH_TB, [] {
                if (g.tb.listSel >= 0) PickRow(g.tb.listSel);
                TbClosePop(&g.tb);
            });
            return;
        }
    }
    if (ctrl && !shift && (vk == 'B' || vk == 'I' || vk == 'U') && g.tb.textBar) {
        Change(CH_TB, [&] {
            bool& flag = vk == 'B' ? g.text.bold : vk == 'I' ? g.text.italic : g.text.underline;
            flag = !flag;
            RestyleText();
        });
        return;
    }
    if (g.editingText) {
        // Characters arrive as WM_CHAR. Esc drops the text; Ctrl+C and Ctrl+S keep it.
        if (vk == VK_ESCAPE) Change(0, [] { DiscardLive(); });
        else if (ctrl && (vk == 'C' || vk == 'S')) Change(CH_TB, [] { CommitText(); });
        if (g.editingText || !ctrl) return;
    }
    if (g.grab != GRAB_NONE) {   // mid-drag only Esc counts
        if (vk == VK_ESCAPE) Finish(OVERLAY_CANCEL);
        return;
    }
    if (vk == VK_ESCAPE) {
        if (g.tb.pop != POP_NONE) Change(CH_TB, [] { TbClosePop(&g.tb); });
        else if (g.bar.menuOpen) Change(CH_BAR, [] { BarCloseMenu(&g.bar); });
        else Finish(OVERLAY_CANCEL);
    } else if (ctrl && vk == 'C' && Finished()) {
        Act(OVERLAY_COPY);   // Finish from the keyboard; Enter does not finish
    } else if (ctrl && vk == 'S' && Finished()) {
        Act(shift ? OVERLAY_SAVE_AS : OVERLAY_SAVE);
    } else if (ctrl && (vk == 'Y' || (vk == 'Z' && shift))) {
        Change(CH_TB, [] { Undo(true); });
    } else if (ctrl && vk == 'Z') {
        Change(CH_TB, [] { Undo(false); });
    } else if ((vk == VK_DELETE || vk == VK_BACK) && g.picked >= 0) {
        Change(CH_TB, [] { DeletePicked(); });
    } else if (ctrl || g.pressed) {
        return;
    } else if (vk >= VK_LEFT && vk <= VK_DOWN) {   // left, up, right, down
        if (Finished()) NudgeSelection(vk == VK_LEFT ? -1 : vk == VK_RIGHT, vk == VK_UP ? -1 : vk == VK_DOWN, shift);
    } else if (vk >= '1' && vk <= (WPARAM)('1' + g.s->paletteCount)) {   // the last digit is the custom color
        Change(CH_TB, [&] {
            g.colorIndex = (int)(vk - '1');
            Restyle(true, false);
        });
    } else if (vk == 'R' || vk == 'W' || vk == 'F') {
        // R, W, F: the mode bar buttons from the keyboard.
        int seg = vk == 'R' ? BAR_REGION : vk == 'W' ? BAR_WINDOW : BAR_FULLSCREEN;
        const RECT& r = g.bar.seg[seg];
        BarClick(POINT{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 });
        Change(CH_BAR, [] { g.bar.hover = BarHitTest(&g.bar, g.cursor); });
    } else {
        int tool = vk == 'V' ? TOOL_SELECT : -1;
        for (int i = 0; i < ToolCount() && tool < 0; i++)
            if ((WPARAM)ToolAt(i)->Key() == vk) tool = ToolAt(i)->Id();
        if (tool >= 0) Change(CH_TB, [&] { SetTool(tool); });
    }
}

static void OnWheel(int delta)
{
    if (ListOpen() && PtInRect(&g.tb.popBox, g.cursor)) {
        Change(CH_TB, [&] {
            TbListScroll(&g.tb, delta > 0 ? -3 : 3);
            int part = TbPopHit(&g.tb, g.cursor);
            g.tb.listHover = part >= POPHIT_ROW ? part - POPHIT_ROW : -1;
        });
        return;
    }
    if (!Finished()) return;
    // With text, the wheel steps the font size through the size list.
    if (g.tb.textBar && (g.tool == TOOL_TEXT || g.editingText || TbHitTest(&g.tb, g.cursor) == TB_FONT_SIZE ||
                         (StyleTarget() && StyleTarget()->tool == TOOL_TEXT))) {
        int size = TbSizeStep(g.text.size, delta > 0 ? 1 : -1);
        if (size == g.text.size) return;
        Change(CH_TB, [&] {
            g.text.size = size;
            RestyleText();
        });
        return;
    }
    // 1 px steps up to 10, 2 px up to 20, 4 px above: the slider's range in about 25 notches.
    int w = g.widthPx;
    if (delta > 0) w += w < 10 ? 1 : w < 20 ? 2 : 4;
    else w -= w <= 10 ? 1 : w <= 20 ? 2 : 4;
    if (w < kMinStrokeWidth) w = kMinStrokeWidth;
    if (w > kMaxStrokeWidth) w = kMaxStrokeWidth;
    if (w == g.widthPx) return;
    Change(CH_TB, [&] {
        g.widthPx = w;
        Restyle(false, true);
    });
}

static LPCWSTR CursorFor(POINT p)
{
    if (g.grab == GRAB_POP || TbPopHit(&g.tb, p) != POPHIT_OUTSIDE) return IDC_ARROW;
    if (OverBar(p) || TbContains(&g.tb, p)) return IDC_ARROW;
    int h = g.grab == GRAB_HANDLE ? g.handle : SelHandleAt(p);
    if (h >= 0 && g.grab != GRAB_DRAW && g.grab != GRAB_MOVE && g.grab != GRAB_SHAPE_HANDLE) {
        static const LPCWSTR kSize[8] = { IDC_SIZENWSE, IDC_SIZENS, IDC_SIZENESW, IDC_SIZEWE,
                                          IDC_SIZENWSE, IDC_SIZENS, IDC_SIZENESW, IDC_SIZEWE };
        return kSize[h];
    }
    if (g.grab == GRAB_MOVE) return IDC_SIZEALL;
    if (g.grab == GRAB_DRAW || g.grab == GRAB_SHAPE_HANDLE) return IDC_CROSS;
    if (Finished() && PtInRect(&g.sel, p)) {
        if (g.tool == TOOL_SELECT) {
            if (ShapeHandleAt(p) >= 0) return IDC_CROSS;
            return DocHitTest(&g.doc, p, HandleHalfAt(p) + 2) >= 0 ? IDC_SIZEALL : IDC_ARROW;
        }
        return g.tool == TOOL_TEXT ? IDC_IBEAM : IDC_CROSS;
    }
    return (g.mode == MODE_REGION || g.dragging) ? IDC_CROSS : IDC_HAND;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    OverlayWindow* w = FromHwnd(hwnd);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (w) Paint(w);
        else ValidateRect(hwnd, nullptr);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, CursorFor(g.cursor)));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (w) { p.x += w->frame->rc.left; p.y += w->frame->rc.top; }
        // Double-click confirms with the Select tool, on an empty part of the selection.
        // With a drawing tool a double-click draws.
        if (msg == WM_LBUTTONDBLCLK && Finished() && g.tool == TOOL_SELECT && !OverBar(p) &&
            !TbContains(&g.tb, p) && PtInRect(&g.sel, p) && SelHandleAt(p) < 0 &&
            DocHitTest(&g.doc, p, HandleHalfAt(p) + 2) < 0) {
            Finish(OVERLAY_CONFIRM);
            return 0;
        }
        OnMouseDown(hwnd, p);
        return 0;
    }
    case WM_MOUSEMOVE:
    case WM_LBUTTONUP: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (w) { p.x += w->frame->rc.left; p.y += w->frame->rc.top; }
        // Clamp to the desktop so a drag past the edge stops at the last pixel.
        if (p.x < g.bounds.left) p.x = g.bounds.left;
        if (p.y < g.bounds.top) p.y = g.bounds.top;
        if (p.x > g.bounds.right - 1) p.x = g.bounds.right - 1;
        if (p.y > g.bounds.bottom - 1) p.y = g.bounds.bottom - 1;
        if (msg == WM_MOUSEMOVE) {
            OnMouseMove(p);
        } else {
            OnMouseUp(p);
            ReleaseCapture();
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        // Capture taken away mid-press: a selection drag is dropped, a shape is finished.
        if (g.grab != GRAB_NONE) GrabUp(g.cursor);
        else if (g.pressed) Change(0, [] { ClearSelection(); });
        return 0;
    case WM_RBUTTONUP:
        if (g.pressed || g.grab != GRAB_NONE) return 0;
        if (g.bar.menuOpen) Change(CH_BAR, [] { BarCloseMenu(&g.bar); });
        else if (g.editingText) Change(CH_TB, [] { CommitText(); });
        else if (g.picked >= 0) Change(0, [] { Unpick(); });
        else if (g.hasSel) Change(0, [] { g.hasSel = false; });
        else Finish(OVERLAY_CANCEL);
        return 0;
    case WM_MOUSEWHEEL:
        OnWheel(GET_WHEEL_DELTA_WPARAM(wp));
        return 0;
    case WM_KEYDOWN:
        OnKey(wp);
        return 0;
    case WM_CHAR:
        OnChar((wchar_t)wp);
        return 0;
    case WM_DISPLAYCHANGE:
        // The frames no longer match the screen layout.
        LogError(L"display changed during capture, cancelled");
        Finish(OVERLAY_CANCEL);
        return 0;
    case WM_DPICHANGED:
        return 0;   // the window keeps its monitor rectangle in physical pixels
    case WM_CLOSE:
        Finish(OVERLAY_CANCEL);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// ---- lifetime ----

static void Cloak(HWND hwnd, BOOL on)
{
    DwmSetWindowAttribute(hwnd, DWMWA_CLOAK, &on, sizeof(on));
}

// Windows lets a process take the foreground only in some cases (for example when it
// received the last input). The daemon's keyboard hook does not count, so a plain
// SetForegroundWindow fails after the hotkey. A zero-distance mouse move injected by this
// process makes it the last input receiver; that is enough on Windows 10 and 11. The
// thread-input attach is the fallback. Returns the step that worked, 0 if none did.
static int TakeForeground(HWND hwnd)
{
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return 1;
    INPUT in = {};
    in.type = INPUT_MOUSE;
    in.mi.dwFlags = MOUSEEVENTF_MOVE;   // dx = dy = 0: the cursor does not move
    SendInput(1, &in, sizeof(in));
    if (SetForegroundWindow(hwnd) && GetForegroundWindow() == hwnd) return 2;
    DWORD fg = GetWindowThreadProcessId(GetForegroundWindow(), nullptr), me = GetCurrentThreadId();
    if (fg && fg != me && AttachThreadInput(me, fg, TRUE)) {
        SetForegroundWindow(hwnd);
        AttachThreadInput(me, fg, FALSE);
        if (GetForegroundWindow() == hwnd) return 3;
    }
    return 0;
}

static HFONT ReadoutFont(UINT dpi)
{
    return CreateFontW(-MulDiv(13, (int)dpi, 96), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                       OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

OverlayAction OverlayRun(const OverlayInput* in, OverlayResult* out)
{
    ZeroMemory(&g, sizeof(g));
    ZeroMemory(out, sizeof(*out));
    g.frames = in->frames;
    g.count = in->count;
    g.windows = in->windows;
    g.windowCount = in->windowCount;
    g.s = in->settings;
    g.exportNow = in->exportNow;
    g.exportCtx = in->exportCtx;
    g.mode = in->startMode;
    SetRectEmpty(&g.bounds);
    UINT maxDpi = 96;
    for (int i = 0; i < g.count; i++) {
        UnionRect(&g.bounds, &g.bounds, &g.frames[i].rc);
        if (g.frames[i].dpi > maxDpi) maxDpi = g.frames[i].dpi;
    }
    BarInit(&g.bar, g.s->theme);
    TbInit(&g.tb, g.s);
    ToolsInit(g.s);
    g.handleHalf = MulDiv(4, (int)maxDpi, 96);
    g.picked = -1;
    g.tool = (g.s->defaultTool == TOOL_SELECT || ToolById(g.s->defaultTool)) ? g.s->defaultTool : TOOL_PEN;
    g.colorIndex = g.s->defaultColorIndex < g.s->paletteCount ? g.s->defaultColorIndex : 0;
    g.widthPx = g.s->widths[g.s->defaultWidthIndex];
    g.customColor = in->customColor & 0xFFFFFF;
    g.text = in->textStyle;
    if (g.text.size < 6 || g.text.size > 200) g.text.size = g.s->fontSize;

    HDC screen = GetDC(nullptr);
    g.bandDC = CreateCompatibleDC(screen);
    g.blackDC = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = 1;
    bi.bmiHeader.biHeight = 1;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits;
    g.black = g.blackDC ? CreateDIBSection(g.blackDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;   // zeroed: black
    if (!g.bandDC || !g.blackDC || !g.black) {
        LogError(L"overlay GDI setup failed");
        OverlayDestroy();
        return OVERLAY_FAILED;
    }
    g.blackOld = SelectObject(g.blackDC, g.black);
    g.pillBrush = CreateSolidBrush(kPill);
    g.lightBrush = CreateSolidBrush(RGB(255, 255, 255));
    g.darkBrush = CreateSolidBrush(RGB(0x20, 0x20, 0x20));

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSW wc = {};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hCursor = nullptr;   // WM_SETCURSOR picks it
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);

    g.prevForeground = GetForegroundWindow();
    // The window under the cursor takes keyboard focus and shows the mode bar.
    GetCursorPos(&g.cursor);
    int focus = MonitorIndexAt(g.cursor);
    if (focus < 0) focus = 0;
    for (int i = 0; i < g.count; i++) {
        OverlayWindow& w = g.win[i];
        w.frame = &g.frames[i];
        const RECT& rc = g.frames[i].rc;
        w.frameDC = CreateCompatibleDC(g.bandDC);
        w.frameOld = w.frameDC ? SelectObject(w.frameDC, g.frames[i].img.dib) : nullptr;
        w.font = ReadoutFont(g.frames[i].dpi);
        w.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"NeonSnip", WS_POPUP, rc.left, rc.top,
                                 rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, inst, nullptr);
        if (!w.hwnd || !w.frameOld || !w.font) {
            LogError(L"overlay window %d failed (%lu)", i, GetLastError());
            OverlayDestroy();
            return OVERLAY_FAILED;
        }
        BOOL off = TRUE;
        DwmSetWindowAttribute(w.hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    }
    PlaceBar(focus);
    g.bar.hover = BarHitTest(&g.bar, g.cursor);
    g.readout = ReadoutBox();

    // Cloaked while the first frame is drawn, so no empty window ever reaches the screen.
    for (int i = 0; i < g.count; i++) {
        Cloak(g.win[i].hwnd, TRUE);
        ShowWindow(g.win[i].hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(g.win[i].hwnd);
    }
    for (int i = 0; i < g.count; i++) Cloak(g.win[i].hwnd, FALSE);
    out->foregroundStep = TakeForeground(g.win[focus].hwnd);
    SetFocus(g.win[focus].hwnd);
    DwmFlush();   // returns after the compositor has shown the uncloaked windows
    QueryPerformanceCounter(&out->shown);
    g.measuring = true;

    MSG m;
    while (!g.done && GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    FillResult(out);
    out->paints = g.paints;
    out->paintTicks = g.paintTicks;
    out->paintMaxTicks = g.paintMaxTicks;
    return g.action;
}

static void FillResult(OverlayResult* out)
{
    out->selection = g.sel;
    out->mode = g.mode;
    out->customColor = g.customColor;
    out->textStyle = g.text;
    out->shapes = g.doc.shapes;
    out->shapeCount = g.doc.count;
}

HWND OverlayOwnerWindow()
{
    return g.win[0].hwnd;
}

HWND OverlayWindowAt(POINT p)
{
    int i = MonitorIndexAt(p);
    return g.win[i < 0 ? 0 : i].hwnd;
}

void OverlayReleaseGraphics()
{
    EffectReset();   // the frames go next; cached blur pixels are not needed for the export
    for (int i = 0; i < g.count; i++) {
        OverlayWindow& w = g.win[i];
        if (w.frameDC) {
            if (w.frameOld) SelectObject(w.frameDC, w.frameOld);   // the frame DIB can be freed after this
            DeleteDC(w.frameDC);
        }
        if (w.font) DeleteObject(w.font);
        w.frameDC = nullptr;
        w.frameOld = nullptr;
        w.font = nullptr;
    }
    BarFree(&g.bar);
    TbFree(&g.tb);
    if (g.mask) HeapFree(GetProcessHeap(), 0, g.mask);
    g.mask = nullptr;
    g.maskCap = 0;
    if (g.band) {
        SelectObject(g.bandDC, g.bandOld);
        DeleteObject(g.band);
    }
    if (g.black) {
        SelectObject(g.blackDC, g.blackOld);
        DeleteObject(g.black);
    }
    if (g.bandDC) DeleteDC(g.bandDC);
    if (g.blackDC) DeleteDC(g.blackDC);
    if (g.pillBrush) DeleteObject(g.pillBrush);
    if (g.lightBrush) DeleteObject(g.lightBrush);
    if (g.darkBrush) DeleteObject(g.darkBrush);
    g.band = g.black = nullptr;
    g.bandDC = g.blackDC = nullptr;
    g.pillBrush = g.lightBrush = g.darkBrush = nullptr;
}

void OverlayDestroy()
{
    OverlayReleaseGraphics();
    DocFree(&g.doc);
    ShapeFree(&g.live);
    ShapeFree(&g.pickedBefore);
    ToolsShutdown();
    for (int i = 0; i < g.count; i++) {
        if (g.win[i].hwnd) DestroyWindow(g.win[i].hwnd);
        g.win[i].hwnd = nullptr;
    }
}
