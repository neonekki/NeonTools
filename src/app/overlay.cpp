#include "app/overlay.h"
#include <windowsx.h>
#include <dwmapi.h>
#include "common/log.h"

// Rendering is plain GDI. The one frame copy per monitor stays selected in a memory DC.
// Each paint composes only the invalid rectangles, in bands of kBand rows, in one shared
// band buffer: copy the frame, dim it with GdiAlphaBlend, copy the selection back undimmed,
// draw the border and the readout, then blit the band to the window. No second full-size
// bitmap exists, and Direct3D is never loaded (PERF.md, Phase 2: Direct2D cost 180 ms
// and over 100 MB on this path).

struct OverlayWindow {
    HWND hwnd;
    const MonitorFrame* frame;
    HDC frameDC;          // holds frame->img.dib
    HGDIOBJ frameOld;
    HFONT font;           // readout font for this monitor's DPI
};

struct OverlayState {
    int count;
    const Settings* s;
    OverlayWindow win[kMaxMonitors];
    RECT bounds;          // union of all monitors
    bool dragging;
    bool hasSel;
    POINT anchor;         // where the drag started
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

static bool HasVisibleSelection()
{
    return (g.dragging || g.hasSel) && g.sel.right > g.sel.left && g.sel.bottom > g.sel.top;
}

// ---- readout ----

static int ReadoutText(wchar_t* text)
{
    int sw = g.sel.right - g.sel.left, sh = g.sel.bottom - g.sel.top;
    if (g.hasSel && !g.dragging) return wsprintfW(text, L"%d \x00D7 %d    Enter to finish, Esc to cancel", sw, sh);
    return wsprintfW(text, L"%d \x00D7 %d", sw, sh);
}

static OverlayWindow* MonitorAt(POINT p)
{
    for (int i = 0; i < g.count; i++)
        if (PtInRect(&g.win[i].frame->rc, p)) return &g.win[i];
    return nullptr;
}

// Box of the readout in virtual-screen pixels: below and right of the corner, flipped to
// stay on the corner's monitor. Empty when no readout is shown.
static RECT ReadoutBox()
{
    RECT r = {};
    OverlayWindow* w = MonitorAt(g.corner);
    if (!w || !HasVisibleSelection() || !g.s->showDimensions) return r;
    wchar_t text[96];
    int len = ReadoutText(text);
    HGDIOBJ old = SelectObject(g.bandDC, w->font);
    SIZE ts = {};
    GetTextExtentPoint32W(g.bandDC, text, len, &ts);
    SelectObject(g.bandDC, old);
    int pad = Scale(w, 6), gap = Scale(w, 14);
    int bw = ts.cx + 2 * pad, bh = ts.cy + 2 * pad;
    const RECT& m = w->frame->rc;
    int x = g.corner.x + gap, y = g.corner.y + gap;
    if (x + bw > m.right) x = g.corner.x - gap - bw;
    if (y + bh > m.bottom) y = g.corner.y - gap - bh;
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
static void ComposeRect(OverlayWindow* w, HDC dc, RECT c)
{
    const RECT& m = w->frame->rc;
    int cw = c.right - c.left;
    if (cw <= 0 || c.bottom <= c.top || !EnsureBand(cw)) return;
    BLENDFUNCTION dim = { AC_SRC_OVER, 0, (BYTE)(g.s->dimOpacity * 255.0f + 0.5f), 0 };

    bool sel = HasVisibleSelection();
    RECT selLocal = g.sel, outer, inner;
    OffsetRect(&selLocal, -m.left, -m.top);
    outer = inner = selLocal;
    InflateRect(&outer, 2, 2);   // the border sits outside the selection, never over captured pixels
    InflateRect(&inner, 1, 1);
    RECT pill = g.readout;
    OffsetRect(&pill, -m.left, -m.top);
    wchar_t text[96];
    int textLen = ReadoutText(text);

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
        if (!IsRectEmpty(&pill) && IntersectRect(&part, &pill, &b)) {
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
        SetViewportOrgEx(g.bandDC, 0, 0, nullptr);
        BitBlt(dc, b.left, b.top, cw, bh, g.bandDC, 0, 0, SRCCOPY);
    }
}

static void Paint(OverlayWindow* w)
{
    if (g.done) return;   // after Finish the frames may be freed
    // Compose each invalid rectangle on its own: a moving selection edge invalidates thin
    // strips, and their bounding box could be most of the screen.
    HRGN rgn = CreateRectRgn(0, 0, 0, 0);
    int kind = GetUpdateRgn(w->hwnd, rgn, FALSE);
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(w->hwnd, &ps);
    alignas(8) BYTE stack[sizeof(RGNDATAHEADER) + 64 * sizeof(RECT)];
    RGNDATA* rd = (RGNDATA*)stack;
    DWORD need = kind > NULLREGION ? GetRegionData(rgn, 0, nullptr) : 0;
    if (need && need <= sizeof(stack) && GetRegionData(rgn, need, rd)) {
        const RECT* r = (const RECT*)rd->Buffer;
        for (DWORD i = 0; i < rd->rdh.nCount; i++) ComposeRect(w, dc, r[i]);
    } else {
        ComposeRect(w, dc, ps.rcPaint);
    }
    EndPaint(w->hwnd, &ps);
    DeleteObject(rgn);
}

// Invalidates everything that differs between the old and the new state: the area that
// changed between the two selections, both borders, and both readout boxes.
static void InvalidateChange(const RECT& oldSel, bool oldShown, const RECT& oldReadout)
{
    HRGN all = CreateRectRgn(0, 0, 0, 0);
    HRGN a = CreateRectRgn(0, 0, 0, 0), b = CreateRectRgn(0, 0, 0, 0), t = CreateRectRgn(0, 0, 0, 0);
    bool newShown = HasVisibleSelection();
    RECT o = oldShown ? oldSel : RECT{}, n = newShown ? g.sel : RECT{};
    SetRectRgn(a, o.left, o.top, o.right, o.bottom);
    SetRectRgn(b, n.left, n.top, n.right, n.bottom);
    CombineRgn(all, a, b, RGN_XOR);
    const RECT* rs[2] = { oldShown ? &o : nullptr, newShown ? &n : nullptr };
    for (const RECT* r : rs) {
        if (!r) continue;
        SetRectRgn(a, r->left - 2, r->top - 2, r->right + 2, r->bottom + 2);
        SetRectRgn(t, r->left + 2, r->top + 2, r->right - 2, r->bottom - 2);
        if (r->right - r->left > 4 && r->bottom - r->top > 4) CombineRgn(a, a, t, RGN_DIFF);
        CombineRgn(all, all, a, RGN_OR);
    }
    const RECT* boxes[2] = { &oldReadout, &g.readout };
    for (const RECT* r : boxes) {
        if (IsRectEmpty(r)) continue;
        SetRectRgn(a, r->left, r->top, r->right, r->bottom);
        CombineRgn(all, all, a, RGN_OR);
    }
    for (int i = 0; i < g.count; i++) {
        const RECT& m = g.win[i].frame->rc;
        SetRectRgn(a, m.left, m.top, m.right, m.bottom);
        if (CombineRgn(t, all, a, RGN_AND) > NULLREGION) {
            OffsetRgn(t, -m.left, -m.top);
            InvalidateRgn(g.win[i].hwnd, t, FALSE);
        }
    }
    DeleteObject(a);
    DeleteObject(b);
    DeleteObject(t);
    DeleteObject(all);
}

// ---- selection ----

static POINT VirtualPoint(HWND hwnd, LPARAM lp)
{
    OverlayWindow* w = FromHwnd(hwnd);
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    if (w) {
        p.x += w->frame->rc.left;
        p.y += w->frame->rc.top;
    }
    // Clamp to the desktop so a drag past the edge stops at the last pixel.
    if (p.x < g.bounds.left) p.x = g.bounds.left;
    if (p.y < g.bounds.top) p.y = g.bounds.top;
    if (p.x > g.bounds.right - 1) p.x = g.bounds.right - 1;
    if (p.y > g.bounds.bottom - 1) p.y = g.bounds.bottom - 1;
    return p;
}

// Applies a state change made by f and repaints what it changed.
template <class F> static void Change(F f)
{
    RECT oldSel = g.sel, oldReadout = g.readout;
    bool oldShown = HasVisibleSelection();
    f();
    g.readout = ReadoutBox();
    InvalidateChange(oldSel, oldShown, oldReadout);
}

static void SetCorner(POINT p)
{
    g.corner = p;
    g.sel.left = p.x < g.anchor.x ? p.x : g.anchor.x;
    g.sel.top = p.y < g.anchor.y ? p.y : g.anchor.y;
    g.sel.right = (p.x > g.anchor.x ? p.x : g.anchor.x) + 1;   // both end pixels are inside
    g.sel.bottom = (p.y > g.anchor.y ? p.y : g.anchor.y) + 1;
}

static void Finish(OverlayAction a)
{
    if (g.done) return;
    g.action = a;
    g.done = true;
    // No WM_QUIT: a message box shown later on this thread would close at once.
    for (int i = 0; i < g.count; i++) ShowWindow(g.win[i].hwnd, SW_HIDE);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        if (OverlayWindow* w = FromHwnd(hwnd)) Paint(w);
        else ValidateRect(hwnd, nullptr);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT p = VirtualPoint(hwnd, lp);
        SetCapture(hwnd);
        Change([&] {
            g.dragging = true;
            g.hasSel = false;
            g.anchor = p;
            SetCorner(p);
        });
        return 0;
    }
    case WM_MOUSEMOVE:
        if (g.dragging) {
            POINT p = VirtualPoint(hwnd, lp);
            if (p.x != g.corner.x || p.y != g.corner.y) Change([&] { SetCorner(p); });
        }
        return 0;
    case WM_LBUTTONUP:
        if (g.dragging) {
            POINT p = VirtualPoint(hwnd, lp);
            Change([&] {
                g.dragging = false;
                SetCorner(p);
                int dx = p.x - g.anchor.x, dy = p.y - g.anchor.y;
                g.hasSel = dx > kDragThreshold || dx < -kDragThreshold || dy > kDragThreshold || dy < -kDragThreshold;
            });
            ReleaseCapture();
        }
        return 0;
    case WM_CAPTURECHANGED:
        if (g.dragging) Change([] { g.dragging = false; });   // capture taken away mid-drag
        return 0;
    case WM_LBUTTONDBLCLK: {
        POINT p = VirtualPoint(hwnd, lp);
        if (g.hasSel && PtInRect(&g.sel, p)) Finish(OVERLAY_CONFIRM);
        return 0;
    }
    case WM_RBUTTONUP:
        if (g.dragging) return 0;
        if (g.hasSel) Change([] { g.hasSel = false; });
        else Finish(OVERLAY_CANCEL);
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) Finish(OVERLAY_CANCEL);
        else if (wp == VK_RETURN && g.hasSel) Finish(OVERLAY_CONFIRM);
        else if (wp == 'C' && (GetKeyState(VK_CONTROL) & 0x8000) && g.hasSel) Finish(OVERLAY_COPY);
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

OverlayAction OverlayRun(const MonitorFrame* frames, int count, const Settings* s, RECT* selection,
                         OverlayTiming* timing)
{
    ZeroMemory(&g, sizeof(g));
    ZeroMemory(timing, sizeof(*timing));
    g.count = count;
    g.s = s;
    SetRectEmpty(&g.bounds);
    for (int i = 0; i < count; i++) UnionRect(&g.bounds, &g.bounds, &frames[i].rc);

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
    g.black = CreateDIBSection(g.blackDC, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);   // zeroed: black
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
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = kClass;
    RegisterClassW(&wc);

    // The window under the cursor takes keyboard focus.
    POINT cur;
    GetCursorPos(&cur);
    int focus = 0;
    for (int i = 0; i < count; i++) {
        OverlayWindow& w = g.win[i];
        w.frame = &frames[i];
        const RECT& rc = frames[i].rc;
        if (PtInRect(&rc, cur)) focus = i;
        w.frameDC = CreateCompatibleDC(g.bandDC);
        w.frameOld = w.frameDC ? SelectObject(w.frameDC, frames[i].img.dib) : nullptr;
        w.font = ReadoutFont(frames[i].dpi);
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

    // Cloaked while the first frame is drawn, so no empty window ever reaches the screen.
    for (int i = 0; i < count; i++) {
        Cloak(g.win[i].hwnd, TRUE);
        ShowWindow(g.win[i].hwnd, SW_SHOWNOACTIVATE);
        UpdateWindow(g.win[i].hwnd);
    }
    for (int i = 0; i < count; i++) Cloak(g.win[i].hwnd, FALSE);
    timing->foregroundStep = TakeForeground(g.win[focus].hwnd);
    SetFocus(g.win[focus].hwnd);
    DwmFlush();   // returns after the compositor has shown the uncloaked windows
    QueryPerformanceCounter(&timing->shown);

    MSG m;
    while (!g.done && GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    *selection = g.sel;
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
