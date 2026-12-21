#include "app/toolbar.h"
#include <math.h>
#include "app/modebar.h"
#include "tools/effect.h"
#include "tools/tool.h"

static const DWORD kConfirm = 0x2EA043;   // green, so it differs from the selected-tool blue
static const DWORD kTipBack = 0x000000;

// ---- the font family list: the fonts installed on this PC, read once per capture process ----

struct FontName {
    wchar_t name[LF_FACESIZE];
    bool symbol;             // a symbol font: its row is drawn in the UI font
};
static const int kMaxFonts = 4096;   // raw entries; a face repeats once per character set
static FontName* g_names;
static int g_nameCount;
static bool g_namesRead;

static int CALLBACK OnFont(const LOGFONTW* lf, const TEXTMETRICW*, DWORD, LPARAM)
{
    if (lf->lfFaceName[0] == L'@' || g_nameCount >= kMaxFonts) return 1;   // @: vertical variants
    FontName& f = g_names[g_nameCount++];
    lstrcpynW(f.name, lf->lfFaceName, LF_FACESIZE);
    f.symbol = lf->lfCharSet == SYMBOL_CHARSET;
    return 1;
}

static void ReadFonts()
{
    if (g_namesRead) return;
    g_namesRead = true;
    g_names = (FontName*)HeapAlloc(GetProcessHeap(), 0, kMaxFonts * sizeof(FontName));
    if (!g_names) return;
    HDC dc = GetDC(nullptr);
    LOGFONTW lf = {};
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(dc, &lf, OnFont, 0, 0);
    ReleaseDC(nullptr, dc);
    // Shell sort by name, then drop repeats.
    for (int gap = g_nameCount / 2; gap > 0; gap /= 2)
        for (int i = gap; i < g_nameCount; i++) {
            FontName t = g_names[i];
            int j = i;
            for (; j >= gap && lstrcmpiW(g_names[j - gap].name, t.name) > 0; j -= gap) g_names[j] = g_names[j - gap];
            g_names[j] = t;
        }
    int n = 0;
    for (int i = 0; i < g_nameCount; i++) {
        if (n > 0 && !lstrcmpiW(g_names[n - 1].name, g_names[i].name)) {
            g_names[n - 1].symbol = g_names[n - 1].symbol && g_names[i].symbol;
            continue;
        }
        g_names[n++] = g_names[i];
    }
    g_nameCount = n;
}

static const int kSizes[] = { 8, 9, 10, 11, 12, 14, 16, 18, 20, 24, 28, 32, 36, 40, 48, 56, 64, 72, 96, 128, 200 };
static const int kSizeCount = ARRAYSIZE(kSizes);

const wchar_t* TbFontAt(int row)
{
    return row >= 0 && row < g_nameCount ? g_names[row].name : L"";
}

int TbSizeAt(int row)
{
    return row >= 0 && row < kSizeCount ? kSizes[row] : 0;
}

int TbSizeStep(int size, int dir)
{
    if (dir > 0) {
        for (int i = 0; i < kSizeCount; i++)
            if (kSizes[i] > size) return kSizes[i];
        return kSizes[kSizeCount - 1];
    }
    for (int i = kSizeCount - 1; i >= 0; i--)
        if (kSizes[i] < size) return kSizes[i];
    return kSizes[0];
}

// Fonts for the list rows, each family drawn in itself. Kept for the rows on screen.
struct RowFont {
    int row;
    UINT dpi;
    HFONT font;
};
static RowFont g_rowFonts[24];

static HFONT RowFontFor(int row, int px, UINT dpi)
{
    RowFont* slot = &g_rowFonts[row % ARRAYSIZE(g_rowFonts)];
    if (slot->font && slot->row == row && slot->dpi == dpi) return slot->font;
    if (slot->font) DeleteObject(slot->font);
    slot->font = CreateFontW(-px, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                             CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, g_names[row].name);
    slot->row = row;
    slot->dpi = dpi;
    return slot->font;
}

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

static HFONT g_styleFonts[3];   // the B, I and U labels

void TbFree(Toolbar* tb)
{
    if (tb->tipFont) DeleteObject(tb->tipFont);
    tb->tipFont = nullptr;
    for (HFONT& f : g_styleFonts) {
        if (f) DeleteObject(f);
        f = nullptr;
    }
    for (RowFont& r : g_rowFonts) {
        if (r.font) DeleteObject(r.font);
        r.font = nullptr;
    }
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
    for (HFONT& f : g_styleFonts) {
        if (f) DeleteObject(f);
        f = nullptr;
    }
    for (int i = 0; i < 3; i++)
        g_styleFonts[i] = CreateFontW(-S(tb, 16), 0, 0, 0, i == 0 ? FW_BOLD : FW_NORMAL, i == 1, i == 2, FALSE,
                                      DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                                      DEFAULT_PITCH, i == 1 ? L"Georgia" : L"Segoe UI");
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
    add(TB_CONFIRM, btn);
    add(TB_CANCEL, btn);
    tb->count = tb->mainCount = n;
    return total;
}

static bool IsGroupStart(int id)
{
    return id == TB_COLOR || id == TB_UNDO || id == TB_SAVE || id == TB_BOLD;
}

// The format bar on the far side of the toolbar from the selection, or the near side when
// the far side has no room. Its items follow the main ones.
static void PlaceText(Toolbar* tb)
{
    tb->count = tb->mainCount;
    SetRectEmpty(&tb->fbox);
    if (!tb->visible || !tb->textBar) return;
    EnsureFont(tb);
    int pad = S(tb, 6), sep = S(tb, 12), btn = S(tb, 32), h = S(tb, 44), gap = S(tb, 6);
    static const int ids[5] = { TB_FONT, TB_FONT_SIZE, TB_BOLD, TB_ITALIC, TB_UNDERLINE };
    int widths[5] = { S(tb, 180), S(tb, 60), btn, btn, btn };
    int total = 2 * pad + sep;
    for (int w : widths) total += w;
    const RECT& m = tb->monRect;
    const RECT& b = tb->box;
    int below = b.bottom + gap, above = b.top - gap - h;
    int y = tb->popBelow ? (below + h <= m.bottom ? below : above) : (above >= m.top ? above : below);
    int x = (b.left + b.right) / 2 - total / 2;
    if (x + total > m.right - gap) x = m.right - gap - total;
    if (x < m.left + gap) x = m.left + gap;
    SetRect(&tb->fbox, x, y, x + total, y + h);
    int cx = x + pad;
    for (int i = 0; i < 5; i++) {
        if (IsGroupStart(ids[i])) cx += sep;
        tb->ids[tb->count] = ids[i];
        SetRect(&tb->items[tb->count++], cx, y + pad, cx + widths[i], y + pad + btn);
        cx += widths[i];
    }
}

void TbShowText(Toolbar* tb, bool show)
{
    if (tb->textBar == show) return;
    tb->textBar = show;
    if (!show && (tb->pop == POP_FONT || tb->pop == POP_SIZE)) TbClosePop(tb);
    if (!show && tb->hover >= TB_FONT) {
        tb->hover = TB_NONE;
        SetRectEmpty(&tb->tip);
    }
    PlaceText(tb);
}

bool TbContains(const Toolbar* tb, POINT p)
{
    return tb->visible && (PtInRect(&tb->box, p) || PtInRect(&tb->fbox, p));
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
    PlaceText(tb);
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
    else if (id == TB_SAVE) lstrcpyW(buf, L"Save  (Ctrl+S)");
    else if (id == TB_CONFIRM) lstrcpyW(buf, L"Finish  (Ctrl+C)");
    else if (id == TB_CANCEL) lstrcpyW(buf, L"Cancel  (Esc)");
    else if (id == TB_FONT) lstrcpyW(buf, L"Font");
    else if (id == TB_FONT_SIZE) lstrcpyW(buf, L"Font size  (mouse wheel)");
    else if (id == TB_BOLD) lstrcpyW(buf, L"Bold  (Ctrl+B)");
    else if (id == TB_ITALIC) lstrcpyW(buf, L"Italic  (Ctrl+I)");
    else if (id == TB_UNDERLINE) lstrcpyW(buf, L"Underline  (Ctrl+U)");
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
    // Above the item's own bar, unless the other bar is there: then below it.
    bool format = i >= tb->mainCount;
    const RECT& bar = format ? tb->fbox : tb->box;
    bool otherAbove = format ? tb->box.top < bar.top : (tb->textBar && tb->fbox.top < bar.top);
    int y = otherAbove ? bar.bottom + gap : bar.top - gap - h;
    if (y < tb->monRect.top) y = bar.bottom + gap;   // no room above: below the bar
    if (y + h > tb->monRect.bottom) y = bar.top - gap - h;
    if (x < tb->monRect.left) x = tb->monRect.left;
    if (x + w > tb->monRect.right) x = tb->monRect.right - w;
    SetRect(&tb->tip, x, y, x + w, y + h);
}

int TbHitTest(const Toolbar* tb, POINT p)
{
    if (!TbContains(tb, p)) return TB_NONE;
    for (int i = 0; i < tb->count; i++)
        if (PtInRect(&tb->items[i], p)) return tb->ids[i];
    return TB_NONE;
}

RECT TbExtent(const Toolbar* tb)
{
    RECT r = {};
    if (!tb->visible) return r;
    UnionRect(&r, &tb->box, &tb->tip);
    UnionRect(&r, &r, &tb->fbox);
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

// Puts a w x h popover under item it, outside both bars: away from the selection when it fits.
static void PlacePop(Toolbar* tb, const RECT& it, int w, int h)
{
    const RECT& m = tb->monRect;
    int gap = S(tb, 6);
    RECT group = tb->box;
    UnionRect(&group, &group, &tb->fbox);
    int x = (it.left + it.right) / 2 - w / 2;
    if (x + w > m.right) x = m.right - w;
    if (x < m.left) x = m.left;
    int below = group.bottom + gap, above = group.top - gap - h;
    int y = tb->popBelow ? (below + h <= m.bottom ? below : above) : (above >= m.top ? above : below);
    SetRect(&tb->popBox, x, y, x + w, y + h);
}

int TbListCount(const Toolbar* tb)
{
    return tb->pop == POP_FONT ? g_nameCount : tb->pop == POP_SIZE ? kSizeCount : 0;
}

static void ClampScroll(Toolbar* tb)
{
    int maxScroll = TbListCount(tb) - tb->rowsShown;
    if (tb->listScroll > maxScroll) tb->listScroll = maxScroll;
    if (tb->listScroll < 0) tb->listScroll = 0;
}

void TbListScroll(Toolbar* tb, int rows)
{
    tb->listScroll += rows;
    ClampScroll(tb);
}

void TbListSelect(Toolbar* tb, int row)
{
    int n = TbListCount(tb);
    if (n <= 0) return;
    if (row < 0) row = 0;
    if (row >= n) row = n - 1;
    tb->listSel = row;
    if (row < tb->listScroll) tb->listScroll = row;
    if (row >= tb->listScroll + tb->rowsShown) tb->listScroll = row - tb->rowsShown + 1;
    ClampScroll(tb);
}

bool TbListFind(Toolbar* tb, const wchar_t* prefix)
{
    int len = lstrlenW(prefix);
    if (len <= 0) return false;
    for (int i = 0; i < TbListCount(tb); i++) {
        wchar_t label[LF_FACESIZE];
        if (tb->pop == POP_FONT) lstrcpynW(label, g_names[i].name, LF_FACESIZE);
        else wsprintfW(label, L"%d", kSizes[i]);
        if (lstrlenW(label) >= len && CompareStringW(LOCALE_USER_DEFAULT, NORM_IGNORECASE, label, len, prefix, len) == CSTR_EQUAL) {
            TbListSelect(tb, i);
            return true;
        }
    }
    return false;
}

void TbOpenList(Toolbar* tb, int kind, const wchar_t* face, int size)
{
    TbClosePop(tb);
    int i = IndexOf(tb, kind == POP_FONT ? TB_FONT : TB_FONT_SIZE);
    if (!tb->visible || i < 0) return;
    if (kind == POP_FONT) ReadFonts();
    EnsureFont(tb);
    SetRectEmpty(&tb->tip);
    tb->pop = kind;
    int n = TbListCount(tb);
    if (n <= 0) {   // no fonts could be read: nothing to list
        tb->pop = POP_NONE;
        return;
    }
    int pad = S(tb, 6);
    tb->rowH = S(tb, kind == POP_FONT ? 28 : 24);
    tb->rowsShown = n < 12 ? n : 12;
    int w = kind == POP_FONT ? S(tb, 280) : S(tb, 84);
    int h = 2 * pad + tb->rowsShown * tb->rowH;
    PlacePop(tb, tb->items[i], w, h);
    const RECT& b = tb->popBox;
    bool bar = n > tb->rowsShown;
    int barW = bar ? S(tb, 10) : 0;
    SetRect(&tb->popRows, b.left + pad, b.top + pad, b.right - pad - barW, b.bottom - pad);
    SetRect(&tb->popBar, b.right - pad - barW + S(tb, 3), b.top + pad, b.right - pad, b.bottom - pad);
    if (!bar) SetRectEmpty(&tb->popBar);
    tb->listHover = -1;
    tb->listScroll = 0;
    int sel = -1;   // the face, or the largest listed size not above size
    for (int k = 0; k < n; k++) {
        if (kind == POP_FONT) {
            if (!lstrcmpiW(g_names[k].name, face)) {
                sel = k;
                break;
            }
        } else if (kSizes[k] <= size) {
            sel = k;
        }
    }
    tb->listSel = sel;
    if (sel >= 0) {
        tb->listScroll = sel - tb->rowsShown / 2;   // the current value in the middle
        ClampScroll(tb);
    }
}

void TbOpenPop(Toolbar* tb, int kind, DWORD color)
{
    TbClosePop(tb);
    int i = IndexOf(tb, kind == POP_COLOR ? TB_CUSTOM : TB_WIDTH);
    if (!tb->visible || i < 0) return;
    EnsureFont(tb);
    SetRectEmpty(&tb->tip);
    int pad = S(tb, 10), w, h;
    if (kind == POP_COLOR) {
        w = pad + S(tb, 150) + S(tb, 10) + S(tb, 16) + pad;
        h = pad + S(tb, 150) + S(tb, 10) + S(tb, 22) + pad;
    } else {
        w = S(tb, 240);
        h = S(tb, 44);
    }
    const RECT& it = tb->items[i];
    PlacePop(tb, it, w, h);
    int x = tb->popBox.left, y = tb->popBox.top;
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
    if (tb->pop == POP_FONT || tb->pop == POP_SIZE) {
        r = tb->popBar;
        InflateRect(&r, S(tb, 3), 0);
        if (!IsRectEmpty(&tb->popBar) && PtInRect(&r, p)) return POPHIT_SCROLL;
        if (!PtInRect(&tb->popRows, p)) return POPHIT_BACK;
        int row = tb->listScroll + (p.y - tb->popRows.top) / tb->rowH;
        return row < TbListCount(tb) ? POPHIT_ROW + row : POPHIT_BACK;
    }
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

// The scroll bar's thumb: its height and top for the current scroll position.
static void Thumb(const Toolbar* tb, int* top, int* height)
{
    int n = TbListCount(tb), track = tb->popBar.bottom - tb->popBar.top;
    int th = n > 0 ? track * tb->rowsShown / n : track;
    if (th < S(tb, 20)) th = S(tb, 20);
    int range = n - tb->rowsShown;
    *height = th;
    *top = tb->popBar.top + (range > 0 ? (track - th) * tb->listScroll / range : 0);
}

bool TbPopDrag(Toolbar* tb, int part, POINT p, DWORD* color, int* widthPx)
{
    if (part == POPHIT_SCROLL) {
        int top, th;
        Thumb(tb, &top, &th);
        int track = tb->popBar.bottom - tb->popBar.top - th, range = TbListCount(tb) - tb->rowsShown;
        if (track <= 0 || range <= 0) return false;
        int old = tb->listScroll;
        tb->listScroll = MulDiv(p.y - tb->popBar.top - th / 2, range, track);
        ClampScroll(tb);
        return tb->listScroll != old;
    }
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

static void DrawText1(const Toolbar* tb, Canvas* c, const wchar_t* text, RECT r, DWORD rgb, UINT align,
                      HFONT font = nullptr)
{
    if (!font) font = tb->tipFont;
    if (!c->dc || !font) return;
    int saved = SaveDC(c->dc);
    IntersectClipRect(c->dc, c->clip.left, c->clip.top, c->clip.right, c->clip.bottom);
    IntersectClipRect(c->dc, r.left, r.top, r.right, r.bottom);
    SelectObject(c->dc, font);
    SetBkMode(c->dc, TRANSPARENT);
    SetTextColor(c->dc, RgbToColorref(rgb));
    DrawTextW(c->dc, text, -1, &r, align | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    RestoreDC(c->dc, saved);
    GdiFlush();
}

// A family or size list: rows, the current value in the accent color, the hovered row
// lighter, and a scroll bar when the rows do not all fit.
static void DrawList(const Toolbar* tb, Canvas* c)
{
    const TbColors& k = tb->colors;
    float ir = (float)S(tb, 5);
    int n = TbListCount(tb);
    RECT test;
    for (int v = 0; v < tb->rowsShown; v++) {
        int row = tb->listScroll + v;
        if (row >= n) break;
        RECT r = { tb->popRows.left, tb->popRows.top + v * tb->rowH, tb->popRows.right, tb->popRows.top + (v + 1) * tb->rowH };
        if (!IntersectRect(&test, &r, &c->clip)) continue;
        DWORD ink = k.icon;
        if (row == tb->listSel) {
            CanvasRoundRect(c, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom, ir);
            CanvasFill(c, k.accent, row == tb->listHover ? 220 : 255);
            ink = k.accentIcon;
        } else if (row == tb->listHover) {
            CanvasRoundRect(c, (float)r.left, (float)r.top, (float)r.right, (float)r.bottom, ir);
            CanvasFill(c, k.hover);
        }
        RECT tr = { r.left + S(tb, 8), r.top, r.right - S(tb, 6), r.bottom };
        if (tb->pop == POP_FONT) {
            HFONT f = g_names[row].symbol ? nullptr : RowFontFor(row, S(tb, 15), tb->dpi);
            DrawText1(tb, c, g_names[row].name, tr, ink, DT_LEFT, f);
        } else {
            wchar_t text[8];
            wsprintfW(text, L"%d", kSizes[row]);
            DrawText1(tb, c, text, tr, ink, DT_LEFT);
        }
    }
    if (!IsRectEmpty(&tb->popBar)) {
        const RECT& b = tb->popBar;
        float r = (b.right - b.left) * 0.5f;
        CanvasRoundRect(c, (float)b.left, (float)b.top, (float)b.right, (float)b.bottom, r);
        CanvasFill(c, k.edge, 120);
        int top, th;
        Thumb(tb, &top, &th);
        CanvasRoundRect(c, (float)b.left, (float)top, (float)b.right, (float)(top + th), r);
        CanvasFill(c, k.icon, 150);
    }
}

// A small down chevron at the right of r: the button opens a list.
static void Chevron(const Toolbar* tb, Canvas* c, const RECT& r, DWORD ink)
{
    float cx = r.right - (float)S(tb, 12), cy = (r.top + r.bottom) * 0.5f, d = (float)S(tb, 3), hw = S(tb, 1) * 0.75f;
    CanvasSegment(c, cx - d, cy - d * 0.5f, cx, cy + d * 0.5f, hw);
    CanvasSegment(c, cx, cy + d * 0.5f, cx + d, cy - d * 0.5f, hw);
    CanvasFill(c, ink);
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
    if (tb->pop == POP_FONT || tb->pop == POP_SIZE) {
        DrawList(tb, c);
    } else if (tb->pop == POP_COLOR) {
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
    const RECT& f = tb->fbox;
    if (tb->textBar && st->text && IntersectRect(&test, &f, &c->clip)) {
        Panel(tb, c, f, r);
        float ir = (float)S(tb, 6);
        const TextStyle& ts = *st->text;
        for (int i = tb->mainCount; i < tb->count; i++) {
            const RECT& it = tb->items[i];
            if (!IntersectRect(&test, &it, &c->clip)) continue;
            int id = tb->ids[i];
            bool on = (id == TB_BOLD && ts.bold) || (id == TB_ITALIC && ts.italic) || (id == TB_UNDERLINE && ts.underline);
            bool open = (id == TB_FONT && tb->pop == POP_FONT) || (id == TB_FONT_SIZE && tb->pop == POP_SIZE);
            DWORD ink = k.icon;
            if (on) {
                CanvasRoundRect(c, (float)it.left, (float)it.top, (float)it.right, (float)it.bottom, ir);
                CanvasFill(c, k.accent, id == tb->hover ? 220 : 255);
                ink = k.accentIcon;
            } else if (id == tb->hover || open) {
                CanvasRoundRect(c, (float)it.left, (float)it.top, (float)it.right, (float)it.bottom, ir);
                CanvasFill(c, k.hover);
            }
            if (id == TB_FONT || id == TB_FONT_SIZE) {
                wchar_t text[LF_FACESIZE];
                if (id == TB_FONT) lstrcpynW(text, ts.face[0] ? ts.face : st->defaultFace, LF_FACESIZE);
                else wsprintfW(text, L"%d", ts.size);
                RECT tr = { it.left + S(tb, 10), it.top, it.right - S(tb, 22), it.bottom };
                DrawText1(tb, c, text, tr, ink, DT_LEFT);
                Chevron(tb, c, it, ink);
            } else {
                const wchar_t* label = id == TB_BOLD ? L"B" : id == TB_ITALIC ? L"I" : L"U";
                DrawText1(tb, c, label, it, ink, DT_CENTER, g_styleFonts[id - TB_BOLD]);
            }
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
