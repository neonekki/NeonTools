#include "app/toolbar.h"
#include <math.h>
#include "app/modebar.h"
#include "tools/effect.h"
#include "tools/tool.h"

static const DWORD kConfirm = 0x2EA043;   // green, so it differs from the selected-tool blue
static const DWORD kTipBack = 0x000000;

void TbInit(Toolbar* tb, const Settings* s)
{
    ZeroMemory(tb, sizeof(*tb));
    tb->s = s;
    tb->monitor = -1;
    tb->hover = TB_NONE;
    tb->frost = s->barStyle == BAR_BLUR;
    tb->dark = ThemeIsDark(s->theme);
    if (tb->dark) tb->colors = { 0x000000, 0x3A3A3E, 0xF2F2F2, 0x2A2A2E, 0x2F6FEB, 0xFFFFFF };
    else tb->colors = { 0xF7F7F8, 0xC9C9CE, 0x1E1E22, 0xE3E3E8, 0x2F6FEB, 0xFFFFFF };
}

void TbFree(Toolbar* tb)
{
    if (tb->tipFont) DeleteObject(tb->tipFont);
    tb->tipFont = nullptr;
}

static int S(const Toolbar* tb, int px)
{
    return MulDiv(px, (int)tb->dpi, 96);
}

int FrostAlpha(bool dark)
{
    return dark ? 165 : 200;
}

bool DrawFrost(Canvas* c, RECT box, float r, int blurPx, DWORD tint, int tintAlpha, DWORD edge)
{
    RECT test;
    if (!c->source) return false;
    if (!IntersectRect(&test, &box, &c->clip)) return true;
    // Read a margin around the panel so its edges blur with what is next to it. The
    // result is cached, so repaints of a still panel cost only the blend.
    RECT src = box;
    InflateRect(&src, blurPx, blurPx);
    const DWORD* img = EffectGet(c->source, src, POINT{ src.left, src.top }, BLUR_GAUSSIAN, blurPx);
    if (!img) return false;
    CanvasRoundRect(c, (float)box.left, (float)box.top, (float)box.right, (float)box.bottom, r);
    CanvasFill(c, edge);
    CanvasRoundRect(c, box.left + 1.0f, box.top + 1.0f, box.right - 1.0f, box.bottom - 1.0f, r - 1.0f);
    CanvasFillImage(c, img, src);
    CanvasRoundRect(c, box.left + 1.0f, box.top + 1.0f, box.right - 1.0f, box.bottom - 1.0f, r - 1.0f);
    CanvasFill(c, tint, tintAlpha);
    return true;
}

// Toolbar and popover background: frosted, or solid when bar_style=solid or frost fails.
static void Panel(const Toolbar* tb, Canvas* c, const RECT& b, float r)
{
    const TbColors& k = tb->colors;
    if (tb->frost && DrawFrost(c, b, r, MulDiv(40, (int)tb->dpi, 96), k.back, FrostAlpha(tb->dark), k.edge)) return;
    CanvasRoundRect(c, (float)b.left, (float)b.top, (float)b.right, (float)b.bottom, r);
    CanvasFill(c, k.edge);
    CanvasRoundRect(c, b.left + 1.0f, b.top + 1.0f, b.right - 1.0f, b.bottom - 1.0f, r - 1.0f);
    CanvasFill(c, k.back);
}

static void EnsureFont(Toolbar* tb)
{
    if (tb->tipFont && tb->tipDpi == tb->dpi) return;
    if (tb->tipFont) DeleteObject(tb->tipFont);
    tb->tipDpi = tb->dpi;
    tb->tipFont = CreateFontW(-S(tb, 12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

// The frame holding p, else the nearest one.
static int MonitorFor(POINT p, const MonitorFrame* frames, int count)
{
    int best = 0;
    long long bestD = -1;
    for (int i = 0; i < count; i++) {
        const RECT& r = frames[i].rc;
        if (PtInRect(&r, p)) return i;
        long long dx = p.x < r.left ? r.left - p.x : p.x >= r.right ? p.x - r.right + 1 : 0;
        long long dy = p.y < r.top ? r.top - p.y : p.y >= r.bottom ? p.y - r.bottom + 1 : 0;
        long long d = dx * dx + dy * dy;
        if (bestD < 0 || d < bestD) { bestD = d; best = i; }
    }
    return best;
}

// Item widths and the total width for one layout.
static int Layout(Toolbar* tb, bool withRedo, int* widths)
{
    int btn = S(tb, 32), sep = S(tb, 12), n = 0, total = 2 * S(tb, 6);
    auto add = [&](int id, int w) {
        tb->ids[n] = id;
        widths[n++] = w;
        total += w;
    };
    add(TB_TOOL + (int)TOOL_SELECT, btn);
    for (int i = 0; i < ToolCount(); i++) add(TB_TOOL + ToolAt(i)->Id(), btn);
    total += sep;
    for (int i = 0; i < tb->s->paletteCount; i++) add(TB_COLOR + i, S(tb, 26));
    add(TB_CUSTOM, S(tb, 26));
    add(TB_WIDTH, btn);
    total += sep;
    add(TB_UNDO, btn);
    if (withRedo) add(TB_REDO, btn);
    total += sep;
    add(TB_SAVE, btn);
    add(TB_COPY, btn);
    add(TB_CONFIRM, btn);
    add(TB_CANCEL, btn);
    tb->count = n;
    return total;
}

static bool IsGroupStart(int id)
{
    return id == TB_COLOR || id == TB_UNDO || id == TB_SAVE;
}

void TbPlace(Toolbar* tb, bool show, RECT sel, const MonitorFrame* frames, int count)
{
    tb->hover = TB_NONE;
    SetRectEmpty(&tb->tip);
    TbClosePop(tb);
    tb->visible = show && count > 0;
    if (!tb->visible) return;
    POINT bottom = { (sel.left + sel.right) / 2, sel.bottom - 1 };
    POINT top = { (sel.left + sel.right) / 2, sel.top };
    int mb = MonitorFor(bottom, frames, count), mt = MonitorFor(top, frames, count);

    tb->monitor = mb;
    tb->dpi = frames[mb].dpi;
    int h = S(tb, 44), gap = S(tb, 10);
    const RECT* below = &frames[mb].rc;
    const RECT* above = &frames[mt].rc;
    bool fitsBelow = sel.bottom + gap + h <= below->bottom;
    bool fitsAbove = sel.top - gap - h >= above->top;
    int pos = tb->s->toolbarPosition, y;
    tb->popBelow = false;
    if (pos != TOOLBAR_ABOVE && fitsBelow) {
        y = sel.bottom + gap;
        tb->popBelow = true;
    } else if (pos != TOOLBAR_BELOW && fitsAbove) {
        tb->monitor = mt;
        tb->dpi = frames[mt].dpi;
        h = S(tb, 44);
        gap = S(tb, 10);
        y = sel.top - gap - h;
    } else {
        y = sel.bottom - gap - h;   // inside, at the bottom: a full-screen selection
        if (y < below->top + gap) y = below->top + gap;
    }
    const RECT& m = frames[tb->monitor].rc;
    tb->monRect = m;

    int widths[kTbMaxItems];
    int total = Layout(tb, true, widths);
    if (total > (m.right - m.left) - 2 * gap) total = Layout(tb, false, widths);   // redo goes first

    int x = (sel.left + sel.right) / 2 - total / 2;
    if (x + total > m.right - gap) x = m.right - gap - total;
    if (x < m.left + gap) x = m.left + gap;
    SetRect(&tb->box, x, y, x + total, y + S(tb, 44));

    int pad = S(tb, 6), sep = S(tb, 12), cx = x + pad;
    for (int i = 0; i < tb->count; i++) {
        if (i > 0 && IsGroupStart(tb->ids[i])) cx += sep;
        SetRect(&tb->items[i], cx, y + pad, cx + widths[i], y + pad + S(tb, 32));
        cx += widths[i];
    }
}

void TbItemName(int id, wchar_t* out, int cch)
{
    wchar_t buf[48];
    if (id == TB_TOOL + (int)TOOL_SELECT) lstrcpyW(buf, L"Select  (V)");
    else if (id >= TB_TOOL && id < TB_COLOR) {
        const ITool* t = ToolById(id - TB_TOOL);
        if (t) wsprintfW(buf, L"%s  (%c)", t->Name(), t->Key());
        else lstrcpyW(buf, L"Tool");
    } else if (id == TB_CUSTOM) lstrcpyW(buf, L"Custom color");
    else if (id >= TB_COLOR && id < TB_WIDTH) wsprintfW(buf, L"Color %d  (%d)", id - TB_COLOR + 1, id - TB_COLOR + 1);
    else if (id == TB_WIDTH) lstrcpyW(buf, L"Thickness  (mouse wheel)");
    else if (id == TB_UNDO) lstrcpyW(buf, L"Undo  (Ctrl+Z)");
    else if (id == TB_REDO) lstrcpyW(buf, L"Redo  (Ctrl+Y)");
    else if (id == TB_SAVE) lstrcpyW(buf, L"Save as  (Ctrl+S)");
    else if (id == TB_COPY) lstrcpyW(buf, L"Copy  (Ctrl+C)");
    else if (id == TB_CONFIRM) lstrcpyW(buf, L"Confirm  (Enter)");
    else if (id == TB_CANCEL) lstrcpyW(buf, L"Cancel  (Esc)");
    else buf[0] = 0;
    lstrcpynW(out, buf, cch);
}

static int IndexOf(const Toolbar* tb, int id)
{
    for (int i = 0; i < tb->count; i++)
        if (tb->ids[i] == id) return i;
    return -1;
}

void TbSetHover(Toolbar* tb, int hit, HDC measureDC)
{
    tb->hover = hit;
    SetRectEmpty(&tb->tip);
    int i = IndexOf(tb, hit);
    if (!tb->visible || i < 0 || tb->pop != POP_NONE) return;   // an open popover has no tooltips
    EnsureFont(tb);
    TbItemName(hit, tb->tipText, 48);
    if (hit == TB_CUSTOM) wsprintfW(tb->tipText, L"Custom color  (%d)", tb->s->paletteCount + 1);
    HGDIOBJ old = SelectObject(measureDC, tb->tipFont);
    SIZE ts = {};
    GetTextExtentPoint32W(measureDC, tb->tipText, lstrlenW(tb->tipText), &ts);
    SelectObject(measureDC, old);
    int pad = S(tb, 6), gap = S(tb, 6);
    int w = ts.cx + 2 * pad, h = ts.cy + pad;
    const RECT& it = tb->items[i];
    int x = (it.left + it.right) / 2 - w / 2;
    int y = tb->box.top - gap - h;
    if (y < tb->monRect.top) y = tb->box.bottom + gap;   // no room above: below the toolbar
    if (x < tb->monRect.left) x = tb->monRect.left;
    if (x + w > tb->monRect.right) x = tb->monRect.right - w;
    SetRect(&tb->tip, x, y, x + w, y + h);
}

int TbHitTest(const Toolbar* tb, POINT p)
{
    if (!tb->visible || !PtInRect(&tb->box, p)) return TB_NONE;
    for (int i = 0; i < tb->count; i++)
        if (PtInRect(&tb->items[i], p)) return tb->ids[i];
    return TB_NONE;
}

RECT TbExtent(const Toolbar* tb)
{
    RECT r = {};
    if (!tb->visible) return r;
    UnionRect(&r, &tb->box, &tb->tip);
    UnionRect(&r, &r, &tb->popBox);
    return r;
}

// ---- icons, in a box of size sz at (x, y) ----

static void Arc(Canvas* c, float cx, float cy, float r, float a0, float a1, float hw)
{
    const int n = 12;
    float px = cx + r * cosf(a0), py = cy + r * sinf(a0);
    for (int i = 1; i <= n; i++) {
        float a = a0 + (a1 - a0) * i / n;
        float qx = cx + r * cosf(a), qy = cy + r * sinf(a);
        CanvasSegment(c, px, py, qx, qy, hw);
        px = qx;
        py = qy;
    }
}

// Undo is a hook bending right with the head pointing left at the top; redo mirrors it.
static void UndoIcon(Canvas* c, float x, float y, float sz, bool mirror)
{
    auto X = [&](float u) { return mirror ? x + (1.0f - u) * sz : x + u * sz; };
    float hw = sz * 0.06f, r = sz * 0.22f;
    float cx = X(0.52f), cy = y + sz * 0.54f;
    const float pi = 3.14159265f;
    if (mirror) Arc(c, cx, cy, r, -pi * 0.5f, -pi * 1.5f, hw);
    else Arc(c, cx, cy, r, -pi * 0.5f, pi * 0.5f, hw);
    CanvasSegment(c, cx, cy + r, X(0.36f), cy + r, hw);
    float head[6] = { X(0.24f), cy - r, X(0.42f), cy - r - sz * 0.13f, X(0.42f), cy - r + sz * 0.13f };
    CanvasPolygon(c, head, 3);
}

static void DrawItemIcon(const Toolbar* tb, Canvas* c, int id, const RECT& it, DWORD ink, const TbState* st)
{
    float sz = (float)S(tb, 20);
    float x = (it.left + it.right) * 0.5f - sz * 0.5f, y = (it.top + it.bottom) * 0.5f - sz * 0.5f;
    float hw = sz * 0.06f;
    auto P = [&](float u, float v, float* out) { out[0] = x + u * sz; out[1] = y + v * sz; };
    if (id == TB_TOOL + (int)TOOL_SELECT) {
        float head[6];
        P(0.30f, 0.16f, head);
        P(0.30f, 0.72f, head + 2);
        P(0.70f, 0.56f, head + 4);
        CanvasPolygon(c, head, 3);
        CanvasSegment(c, x + sz * 0.46f, y + sz * 0.58f, x + sz * 0.60f, y + sz * 0.84f, hw * 1.3f);
        CanvasFill(c, ink);
    } else if (id >= TB_TOOL && id < TB_COLOR) {
        const ITool* t = ToolById(id - TB_TOOL);
        if (t) t->DrawIcon(c, x, y, sz, ink);
    } else if (id == TB_CUSTOM) {
        // A ring of twelve hues around a dot of the custom color.
        float cx = (it.left + it.right) * 0.5f, cy = (it.top + it.bottom) * 0.5f;
        if (st->colorIndex == tb->s->paletteCount) {
            CanvasDisc(c, cx, cy, sz * 0.40f);
            CanvasFill(c, tb->colors.icon);
            CanvasDisc(c, cx, cy, sz * 0.33f);
            CanvasFill(c, tb->colors.back);
        }
        const float pi = 3.14159265f;
        for (int k = 0; k < 12; k++) {
            Arc(c, cx, cy, sz * 0.225f, k * pi / 6, (k + 1) * pi / 6, sz * 0.05f);
            CanvasFill(c, HsvToRgb(k * 30.0f, 1.0f, 1.0f));
        }
        CanvasDisc(c, cx, cy, sz * 0.14f);
        CanvasFill(c, st->custom);
    } else if (id >= TB_COLOR && id < TB_WIDTH) {
        int i = id - TB_COLOR;
        float cx = (it.left + it.right) * 0.5f, cy = (it.top + it.bottom) * 0.5f;
        if (i == st->colorIndex) {
            CanvasDisc(c, cx, cy, sz * 0.40f);
            CanvasFill(c, tb->colors.icon);
            CanvasDisc(c, cx, cy, sz * 0.33f);
            CanvasFill(c, tb->colors.back);
        }
        CanvasDisc(c, cx, cy, sz * 0.26f);
        CanvasFill(c, tb->colors.edge);
        CanvasDisc(c, cx, cy, sz * 0.26f - 1.0f);
        CanvasFill(c, tb->s->palette[i]);
    } else if (id == TB_WIDTH) {
        // A line that grows with the thickness, so it never looks like a palette dot.
        int w = st->widthPx < 24 ? st->widthPx : 24;
        float hwi = sz * (0.03f + 0.11f * (w - 1) / 23.0f);
        CanvasSegment(c, x + sz * 0.22f, y + sz * 0.5f, x + sz * 0.78f, y + sz * 0.5f, hwi);
        CanvasFill(c, ink);
    } else if (id == TB_UNDO || id == TB_REDO) {
        UndoIcon(c, x, y, sz, id == TB_REDO);
        bool on = id == TB_UNDO ? st->canUndo : st->canRedo;
        CanvasFill(c, ink, on ? 255 : 90);
    } else if (id == TB_SAVE) {
        CanvasSegment(c, x + sz * 0.5f, y + sz * 0.16f, x + sz * 0.5f, y + sz * 0.52f, hw);
        float head[6];
        P(0.5f, 0.66f, head);
        P(0.34f, 0.46f, head + 2);
        P(0.66f, 0.46f, head + 4);
        CanvasPolygon(c, head, 3);
        CanvasSegment(c, x + sz * 0.20f, y + sz * 0.62f, x + sz * 0.20f, y + sz * 0.82f, hw);
        CanvasSegment(c, x + sz * 0.20f, y + sz * 0.82f, x + sz * 0.80f, y + sz * 0.82f, hw);
        CanvasSegment(c, x + sz * 0.80f, y + sz * 0.82f, x + sz * 0.80f, y + sz * 0.62f, hw);
        CanvasFill(c, ink);
    } else if (id == TB_COPY) {
        CanvasSegment(c, x + sz * 0.22f, y + sz * 0.60f, x + sz * 0.22f, y + sz * 0.20f, hw);
        CanvasSegment(c, x + sz * 0.22f, y + sz * 0.20f, x + sz * 0.60f, y + sz * 0.20f, hw);
        CanvasRectStroke(c, x + sz * 0.38f, y + sz * 0.36f, x + sz * 0.78f, y + sz * 0.82f, hw);
        CanvasFill(c, ink);
    } else if (id == TB_CONFIRM) {
        CanvasSegment(c, x + sz * 0.24f, y + sz * 0.52f, x + sz * 0.42f, y + sz * 0.70f, hw * 1.2f);
        CanvasSegment(c, x + sz * 0.42f, y + sz * 0.70f, x + sz * 0.78f, y + sz * 0.30f, hw * 1.2f);
        CanvasFill(c, ink);
    } else if (id == TB_CANCEL) {
        CanvasSegment(c, x + sz * 0.28f, y + sz * 0.28f, x + sz * 0.72f, y + sz * 0.72f, hw);
        CanvasSegment(c, x + sz * 0.72f, y + sz * 0.28f, x + sz * 0.28f, y + sz * 0.72f, hw);
        CanvasFill(c, ink);
    }
}

// ---- popovers ----

int SliderWidth(float t)
{
    if (t < 0) t = 0;
    if (t > 1) t = 1;
    return kMinStrokeWidth + (int)((kMaxStrokeWidth - kMinStrokeWidth) * t * t + 0.5f);
}

float SliderPos(int widthPx)
{
    if (widthPx <= kMinStrokeWidth) return 0;
    if (widthPx >= kMaxStrokeWidth) return 1;
    return sqrtf((float)(widthPx - kMinStrokeWidth) / (kMaxStrokeWidth - kMinStrokeWidth));
}

void TbClosePop(Toolbar* tb)
{
    tb->pop = POP_NONE;
    SetRectEmpty(&tb->popBox);
}

void TbOpenPop(Toolbar* tb, int kind, DWORD color)
{
    TbClosePop(tb);
    int i = IndexOf(tb, kind == POP_COLOR ? TB_CUSTOM : TB_WIDTH);
    if (!tb->visible || i < 0) return;
    EnsureFont(tb);
    SetRectEmpty(&tb->tip);
    int pad = S(tb, 10), gap = S(tb, 6), w, h;
    if (kind == POP_COLOR) {
        w = pad + S(tb, 150) + S(tb, 10) + S(tb, 16) + pad;
        h = pad + S(tb, 150) + S(tb, 10) + S(tb, 22) + pad;
    } else {
        w = S(tb, 240);
        h = S(tb, 44);
    }
    const RECT& it = tb->items[i];
    const RECT& m = tb->monRect;
    int x = (it.left + it.right) / 2 - w / 2;
    if (x + w > m.right) x = m.right - w;
    if (x < m.left) x = m.left;
    int below = tb->box.bottom + gap, above = tb->box.top - gap - h;
    int y = tb->popBelow ? (below + h <= m.bottom ? below : above) : (above >= m.top ? above : below);
    SetRect(&tb->popBox, x, y, x + w, y + h);
    tb->pop = kind;
    if (kind == POP_COLOR) {
        RgbToHsv(color, &tb->hue, &tb->sat, &tb->val);
        int side = S(tb, 150);
        SetRect(&tb->popSv, x + pad, y + pad, x + pad + side, y + pad + side);
        SetRect(&tb->popHue, tb->popSv.right + S(tb, 10), tb->popSv.top, tb->popSv.right + S(tb, 26), tb->popSv.bottom);
        SetRect(&tb->popSwatch, x + pad, tb->popSv.bottom + S(tb, 10), x + pad + S(tb, 40), tb->popSv.bottom + S(tb, 32));
    } else {
        int cy = y + h / 2;
        SetRect(&tb->popTrack, x + S(tb, 18), cy, x + w - S(tb, 70), cy + 1);
    }
}

int TbPopHit(const Toolbar* tb, POINT p)
{
    if (tb->pop == POP_NONE || !PtInRect(&tb->popBox, p)) return POPHIT_OUTSIDE;
    int k = S(tb, 4);   // a little slack around the parts, so their edges are easy to grab
    RECT r;
    if (tb->pop == POP_COLOR) {
        r = tb->popSv;
        InflateRect(&r, k, k);
        if (PtInRect(&r, p)) return POPHIT_SV;
        r = tb->popHue;
        InflateRect(&r, k, k);
        if (PtInRect(&r, p)) return POPHIT_HUE;
    } else {
        r = tb->popTrack;
        InflateRect(&r, S(tb, 10), S(tb, 12));
        if (PtInRect(&r, p)) return POPHIT_TRACK;
    }
    return POPHIT_BACK;
}

static float Unit(int v, int lo, int hi)
{
    if (hi <= lo) return 0;
    float t = (v - lo) / (float)(hi - lo);
    return t < 0 ? 0 : t > 1 ? 1 : t;
}

bool TbPopDrag(Toolbar* tb, int part, POINT p, DWORD* color, int* widthPx)
{
    if (part == POPHIT_TRACK && tb->pop == POP_WIDTH) {
        int w = SliderWidth(Unit(p.x, tb->popTrack.left, tb->popTrack.right));
        if (w == *widthPx) return false;
        *widthPx = w;
        return true;
    }
    if (tb->pop != POP_COLOR) return false;
    if (part == POPHIT_SV) {
        tb->sat = Unit(p.x, tb->popSv.left, tb->popSv.right - 1);
        tb->val = 1.0f - Unit(p.y, tb->popSv.top, tb->popSv.bottom - 1);
    } else if (part == POPHIT_HUE) {
        tb->hue = 360.0f * Unit(p.y, tb->popHue.top, tb->popHue.bottom - 1);
        if (tb->hue >= 360.0f) tb->hue = 359.9f;
    } else {
        return false;
    }
    DWORD c = HsvToRgb(tb->hue, tb->sat, tb->val);
    if (c == *color) return false;
    *color = c;
    return true;
}

// Writes rgb(x, y) into every pixel of r inside the clip, keeping the alpha byte.
template <class F> static void FillPixels(Canvas* c, const RECT& r, F rgb)
{
    RECT u;
    if (!IntersectRect(&u, &r, &c->clip)) return;
    for (int y = u.top; y < u.bottom; y++) {
        DWORD* d = &c->px[(y - c->oy) * c->stride + (u.left - c->ox)];
        for (int x = u.left; x < u.right; x++, d++) *d = (*d & 0xFF000000) | rgb(x, y);
    }
}

static void DrawText1(const Toolbar* tb, Canvas* c, const wchar_t* text, RECT r, DWORD rgb, UINT align)
{
    if (!c->dc || !tb->tipFont) return;
    int saved = SaveDC(c->dc);
    IntersectClipRect(c->dc, c->clip.left, c->clip.top, c->clip.right, c->clip.bottom);
    SelectObject(c->dc, tb->tipFont);
    SetBkMode(c->dc, TRANSPARENT);
    SetTextColor(c->dc, RgbToColorref(rgb));
    DrawTextW(c->dc, text, -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    RestoreDC(c->dc, saved);
    GdiFlush();
}

static void DrawPop(const Toolbar* tb, Canvas* c, const TbState* st)
{
    const RECT& b = tb->popBox;
    RECT test;
    if (tb->pop == POP_NONE || !IntersectRect(&test, &b, &c->clip)) return;
    const TbColors& k = tb->colors;
    float r = (float)S(tb, 10);
    Panel(tb, c, b, r);
    wchar_t text[16];
    if (tb->pop == POP_COLOR) {
        const RECT& sv = tb->popSv;
        float w = (float)(sv.right - sv.left - 1), h = (float)(sv.bottom - sv.top - 1);
        float hue = tb->hue;
        FillPixels(c, sv, [&](int x, int y) { return HsvToRgb(hue, (x - sv.left) / w, 1.0f - (y - sv.top) / h); });
        const RECT& hb = tb->popHue;
        float hh = (float)(hb.bottom - hb.top - 1);
        FillPixels(c, hb, [&](int, int y) { return HsvToRgb(360.0f * (y - hb.top) / hh, 1.0f, 1.0f); });
        // Markers: a ring at the picked point, a bar across the hue strip.
        float mx = sv.left + 0.5f + tb->sat * w, my = sv.top + 0.5f + (1.0f - tb->val) * h;
        CanvasDisc(c, mx, my, (float)S(tb, 7) + 1.0f);
        CanvasFill(c, 0x000000, 140);
        CanvasDisc(c, mx, my, (float)S(tb, 7));
        CanvasFill(c, 0xFFFFFF);
        CanvasDisc(c, mx, my, (float)S(tb, 5));
        CanvasFill(c, st->custom);
        float hy = hb.top + 0.5f + tb->hue / 360.0f * hh, t = (float)S(tb, 3);
        CanvasRoundRect(c, hb.left - t - 1, hy - t - 1, hb.right + t + 1, hy + t + 1, t + 1);
        CanvasFill(c, 0x000000, 140);
        CanvasRoundRect(c, hb.left - t, hy - t, hb.right + t, hy + t, t);
        CanvasFill(c, 0xFFFFFF);
        const RECT& sw = tb->popSwatch;
        float sr = (float)S(tb, 5);
        CanvasRoundRect(c, (float)sw.left, (float)sw.top, (float)sw.right, (float)sw.bottom, sr);
        CanvasFill(c, k.edge);
        CanvasRoundRect(c, sw.left + 1.0f, sw.top + 1.0f, sw.right - 1.0f, sw.bottom - 1.0f, sr - 1.0f);
        CanvasFill(c, st->custom);
        wsprintfW(text, L"#%06X", st->custom & 0xFFFFFF);
        RECT tr = { sw.right + S(tb, 10), sw.top, tb->popHue.right, sw.bottom };
        DrawText1(tb, c, text, tr, k.icon, DT_LEFT);
    } else {
        const RECT& tr = tb->popTrack;
        float y = (float)tr.top + 0.5f, x0 = (float)tr.left, x1 = (float)tr.right;
        float kx = x0 + SliderPos(st->widthPx) * (x1 - x0), hw = (float)S(tb, 2);
        CanvasSegment(c, x0, y, x1, y, hw);
        CanvasFill(c, k.edge);
        CanvasSegment(c, x0, y, kx, y, hw);
        CanvasFill(c, k.accent);
        CanvasDisc(c, kx, y, (float)S(tb, 8));
        CanvasFill(c, k.accentIcon);
        CanvasDisc(c, kx, y, (float)S(tb, 6));
        CanvasFill(c, k.accent);
        wsprintfW(text, L"%d px", st->widthPx);
        RECT lr = { tr.right + S(tb, 14), b.top, b.right - S(tb, 10), b.bottom };
        DrawText1(tb, c, text, lr, k.icon, DT_RIGHT);
    }
}

void TbDraw(const Toolbar* tb, Canvas* c, const TbState* st)
{
    if (!tb->visible) return;
    const TbColors& k = tb->colors;
    float r = (float)S(tb, 10);
    const RECT& b = tb->box;
    RECT test;
    if (IntersectRect(&test, &b, &c->clip)) {
        Panel(tb, c, b, r);
        float ir = (float)S(tb, 6);
        for (int i = 0; i < tb->count; i++) {
            const RECT& it = tb->items[i];
            if (!IntersectRect(&test, &it, &c->clip)) continue;
            int id = tb->ids[i];
            bool selected = id == TB_TOOL + st->tool;
            DWORD ink = k.icon;
            if (id == TB_CONFIRM || selected) {
                CanvasRoundRect(c, (float)it.left, (float)it.top, (float)it.right, (float)it.bottom, ir);
                CanvasFill(c, id == TB_CONFIRM ? kConfirm : k.accent, id == tb->hover ? 220 : 255);
                ink = k.accentIcon;
            } else if (id == tb->hover) {
                CanvasRoundRect(c, (float)it.left, (float)it.top, (float)it.right, (float)it.bottom, ir);
                CanvasFill(c, k.hover);
            }
            DrawItemIcon(tb, c, id, it, ink, st);
        }
    }
    const RECT& t = tb->tip;
    if (!IsRectEmpty(&t) && IntersectRect(&test, &t, &c->clip)) {
        CanvasRoundRect(c, (float)t.left, (float)t.top, (float)t.right, (float)t.bottom, (float)S(tb, 5));
        CanvasFill(c, kTipBack, 235);
        if (c->dc && tb->tipFont) {
            int saved = SaveDC(c->dc);
            IntersectClipRect(c->dc, c->clip.left, c->clip.top, c->clip.right, c->clip.bottom);
            SelectObject(c->dc, tb->tipFont);
            SetBkMode(c->dc, TRANSPARENT);
            SetTextColor(c->dc, RGB(0xF2, 0xF2, 0xF2));
            RECT tr = t;
            DrawTextW(c->dc, tb->tipText, -1, &tr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            RestoreDC(c->dc, saved);
            GdiFlush();
        }
    }
    DrawPop(tb, c, st);
}
