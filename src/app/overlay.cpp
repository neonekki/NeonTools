#include "app/overlay.h"
#include <windowsx.h>
#include <dwmapi.h>
#include "app/modebar.h"
#include "common/log.h"

// Rendering is plain GDI. The one frame copy per monitor stays selected in a memory DC.
// Each paint composes only the invalid rectangles, in bands of kBand rows, in one shared
// band buffer: copy the frame, dim it with GdiAlphaBlend, copy the highlighted rectangle
// back undimmed, draw its border, the size readout and the mode bar, then blit the band to
// the window. No second full-size bitmap exists, and no GPU stack is loaded (PERF.md,
// Phase 2: Direct2D cost about 140 ms and over 100 MB on this path).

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
};
static OverlayState g;

static const wchar_t kClass[] = L"PicoShotOverlay";
static const int kDragThreshold = 3;   // pixels of movement before a press becomes a drag
static const int kBand = 128;          // rows per compose band
static const COLORREF kPill = RGB(0x1C, 0x1C, 0x1E);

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

// Where the readout sits: the moving corner of a drag or a selection, else the cursor.
static POINT ReadoutAnchor()
{
    return (g.dragging || g.hasSel) ? g.corner : g.cursor;
}

// ---- readout ----

static int ReadoutText(const RECT& r, wchar_t* text)
{
    int sw = r.right - r.left, sh = r.bottom - r.top;
    if (g.hasSel && !g.dragging) return wsprintfW(text, L"%d \x00D7 %d    Enter to finish, Esc to cancel", sw, sh);
    return wsprintfW(text, L"%d \x00D7 %d", sw, sh);
}

// Box of the readout in virtual-screen pixels: below and right of the anchor, flipped to
// stay on the anchor's monitor. Empty when no readout is shown.
static RECT ReadoutBox()
{
    RECT r = {}, h;
    POINT at = ReadoutAnchor();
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
    return true;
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

    for (int top = c.top; top < c.bottom; top += kBand) {
        RECT b = { c.left, top, c.right, top + kBand < c.bottom ? top + kBand : c.bottom };
        int bh = b.bottom - b.top;
        // Band coordinates = client coordinates shifted by the viewport origin.
        SetViewportOrgEx(g.bandDC, 0, 0, nullptr);
        BitBlt(g.bandDC, 0, 0, cw, bh, w->frameDC, b.left, b.top, SRCCOPY);
        GdiAlphaBlend(g.bandDC, 0, 0, cw, bh, g.blackDC, 0, 0, 1, 1, dim);
        SetViewportOrgEx(g.bandDC, -b.left, -b.top, nullptr);
        RECT part;
        if (sel && IntersectRect(&part, &outer, &b)) {
            FrameRect(g.bandDC, &outer, g.darkBrush);
            FrameRect(g.bandDC, &inner, g.lightBrush);
            if (IntersectRect(&part, &selLocal, &b))
                BitBlt(g.bandDC, part.left, part.top, part.right - part.left, part.bottom - part.top, w->frameDC,
                       part.left, part.top, SRCCOPY);
        }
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
            // The bar draws in virtual-screen pixels.
            SetViewportOrgEx(g.bandDC, -b.left - m.left, -b.top - m.top, nullptr);
            BarDraw(&g.bar, g.bandDC, g.mode);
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
}

// ---- state changes ----

struct Snapshot {
    bool shown;
    RECT hl, readout, bar;
    int barMonitor;
};

static Snapshot Take()
{
    Snapshot s = {};
    s.shown = Highlight(&s.hl);
    if (!s.shown) SetRectEmpty(&s.hl);
    s.readout = g.readout;
    s.bar = BarExtent(&g.bar);
    s.barMonitor = g.bar.monitor;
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
static void InvalidateChange(const Snapshot& a, const Snapshot& b, bool barChanged)
{
    HRGN all = CreateRectRgn(0, 0, 0, 0), t1 = CreateRectRgn(0, 0, 0, 0), t2 = CreateRectRgn(0, 0, 0, 0);
    SetRectRgn(t1, a.hl.left, a.hl.top, a.hl.right, a.hl.bottom);
    SetRectRgn(t2, b.hl.left, b.hl.top, b.hl.right, b.hl.bottom);
    CombineRgn(all, t1, t2, RGN_XOR);
    const Snapshot* both[2] = { &a, &b };
    for (const Snapshot* s : both) {
        if (s->shown) {
            const RECT& r = s->hl;
            SetRectRgn(t1, r.left - 2, r.top - 2, r.right + 2, r.bottom + 2);
            if (r.right - r.left > 4 && r.bottom - r.top > 4) {
                SetRectRgn(t2, r.left + 2, r.top + 2, r.right - 2, r.bottom - 2);
                CombineRgn(t1, t1, t2, RGN_DIFF);
            }
            CombineRgn(all, all, t1, RGN_OR);
        }
        AddRect(all, t1, s->readout);
        if (barChanged) AddRect(all, t1, s->bar);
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

// Applies a state change made by f and repaints what it changed. The bar is repainted
// when barChanged is set (hover, mode, menu or monitor change).
template <class F> static void Change(bool barChanged, F f)
{
    Snapshot before = Take();
    f();
    g.readout = ReadoutBox();
    Snapshot after = Take();
    if (after.barMonitor != before.barMonitor) barChanged = true;
    InvalidateChange(before, after, barChanged);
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

static void SetMode(int mode)
{
    g.mode = mode;
    ClearSelection();
    BarCloseMenu(&g.bar);
}

static void Finish(OverlayAction a)
{
    if (g.done) return;
    g.action = a;
    g.done = true;
    // No WM_QUIT: a message box shown later on this thread would close at once.
    for (int i = 0; i < g.count; i++) ShowWindow(g.win[i].hwnd, SW_HIDE);
}

// ---- input ----

// A click on the bar or its dropdown. Returns false if p is not on the bar.
static bool BarClick(POINT p)
{
    int hit = BarHitTest(&g.bar, p);
    if (hit == BAR_NONE) return false;
    Change(true, [&] {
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

static void OnMouseDown(HWND hwnd, POINT p)
{
    g.cursor = p;
    if (BarClick(p)) return;
    if (g.bar.menuOpen) {   // a click outside the open dropdown only closes it
        Change(true, [] { BarCloseMenu(&g.bar); });
        return;
    }
    SetCapture(hwnd);
    Change(false, [&] {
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
    POINT old = g.cursor;
    if (g.pressed) {
        g.cursor = p;
        int dx = p.x - g.anchor.x, dy = p.y - g.anchor.y;
        bool moved = dx > kDragThreshold || dx < -kDragThreshold || dy > kDragThreshold || dy < -kDragThreshold;
        if (!g.dragging && moved) {
            // A drag in Window or Fullscreen mode selects a region instead.
            Change(true, [&] {
                g.mode = MODE_REGION;
                g.hasSel = false;
                g.dragging = true;
                SetCorner(p);
            });
        } else if (g.dragging && (p.x != g.corner.x || p.y != g.corner.y)) {
            Change(false, [&] { SetCorner(p); });
        }
        return;
    }
    // Hover: bar segments, the window or monitor under the cursor, and the bar following
    // the cursor to another monitor.
    int hover = BarHitTest(&g.bar, p);
    int mon = MonitorIndexAt(p);
    bool moveBar = mon >= 0 && mon != g.bar.monitor && !g.bar.menuOpen;
    RECT before, after;
    g.cursor = old;
    bool hadHl = Highlight(&before);
    g.cursor = p;
    bool hasHl = Highlight(&after);
    bool hlChanged = hadHl != hasHl || (hasHl && !EqualRect(&before, &after));
    bool readoutMoves = hasHl && !g.hasSel && g.s->showDimensions;
    g.cursor = old;   // the snapshot before the change must see the old cursor
    if (hover != g.bar.hover || moveBar || hlChanged || readoutMoves) {
        Change(hover != g.bar.hover || moveBar, [&] {
            g.cursor = p;
            g.bar.hover = hover;
            if (moveBar) {
                PlaceBar(mon);
                g.bar.hover = BarHitTest(&g.bar, p);
            }
        });
    }
    g.cursor = p;
}

static void OnMouseUp(POINT p)
{
    if (!g.pressed) return;
    Change(false, [&] {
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

static void OnKey(WPARAM vk)
{
    bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (vk == VK_ESCAPE) {
        if (g.bar.menuOpen) Change(true, [] { BarCloseMenu(&g.bar); });
        else Finish(OVERLAY_CANCEL);
    } else if (vk == VK_RETURN && g.hasSel && !g.dragging) {
        Finish(OVERLAY_CONFIRM);
    } else if (vk == 'C' && ctrl && g.hasSel && !g.dragging) {
        Finish(OVERLAY_COPY);
    } else if (!ctrl && !g.pressed && (vk == 'R' || vk == 'W' || vk == 'F')) {
        // R, W, F: the mode bar buttons from the keyboard.
        int seg = vk == 'R' ? BAR_REGION : vk == 'W' ? BAR_WINDOW : BAR_FULLSCREEN;
        const RECT& r = g.bar.seg[seg];
        BarClick(POINT{ (r.left + r.right) / 2, (r.top + r.bottom) / 2 });
        Change(true, [] { g.bar.hover = BarHitTest(&g.bar, g.cursor); });
    }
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
            bool cross = g.mode == MODE_REGION || g.dragging;
            SetCursor(LoadCursorW(nullptr, OverBar(g.cursor) ? IDC_ARROW : cross ? IDC_CROSS : IDC_HAND));
            return TRUE;
        }
        break;
    case WM_LBUTTONDOWN:
    case WM_LBUTTONDBLCLK: {
        POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
        if (w) { p.x += w->frame->rc.left; p.y += w->frame->rc.top; }
        if (msg == WM_LBUTTONDBLCLK && g.hasSel && !OverBar(p) && PtInRect(&g.sel, p)) {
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
        if (g.pressed) Change(false, [] { ClearSelection(); });   // capture taken away mid-press
        return 0;
    case WM_RBUTTONUP:
        if (g.pressed) return 0;
        if (g.bar.menuOpen) Change(true, [] { BarCloseMenu(&g.bar); });
        else if (g.hasSel) Change(false, [] { g.hasSel = false; });
        else Finish(OVERLAY_CANCEL);
        return 0;
    case WM_KEYDOWN:
        OnKey(wp);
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
    g.mode = in->startMode;
    SetRectEmpty(&g.bounds);
    for (int i = 0; i < g.count; i++) UnionRect(&g.bounds, &g.bounds, &g.frames[i].rc);
    BarInit(&g.bar, g.s->theme);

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
        w.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, kClass, L"PicoShot", WS_POPUP, rc.left, rc.top,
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

    MSG m;
    while (!g.done && GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    out->selection = g.sel;
    out->mode = g.mode;
    return g.action;
}

HWND OverlayOwnerWindow()
{
    return g.win[0].hwnd;
}

void OverlayReleaseGraphics()
{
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
    for (int i = 0; i < g.count; i++) {
        if (g.win[i].hwnd) DestroyWindow(g.win[i].hwnd);
        g.win[i].hwnd = nullptr;
    }
}
