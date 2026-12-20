// Text: click to place, type, Enter or a click elsewhere commits (the overlay decides).
// Shift+Enter starts a new line. Font family, size, bold, italic and underline come from
// the shape (the text format bar); an empty face means [annotation] font. Drawn with GDI grayscale anti-aliasing, which works on
// the 32-bit pixels of a DIB section.
#include "tools/tool.h"

struct FontEntry {
    int px;
    wchar_t face[LF_FACESIZE];
    bool bold, italic, underline;
    HFONT font;
};

static wchar_t g_face[64] = L"Segoe UI";
static FontEntry g_fonts[8];
static int g_fontCount;
static HDC g_measure;

static HFONT FontFor(const Shape* s)
{
    const wchar_t* face = s->face[0] ? s->face : g_face;
    for (int i = 0; i < g_fontCount; i++) {
        const FontEntry& e = g_fonts[i];
        if (e.px == s->fontPx && e.bold == s->bold && e.italic == s->italic && e.underline == s->underline &&
            !lstrcmpiW(e.face, face))
            return e.font;
    }
    HFONT f = CreateFontW(-s->fontPx, 0, 0, 0, s->bold ? FW_BOLD : FW_NORMAL, s->italic, s->underline, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                          face);
    if (!f) return (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    if (g_fontCount == 8) {   // full: drop the oldest
        DeleteObject(g_fonts[0].font);
        MoveMemory(g_fonts, g_fonts + 1, 7 * sizeof(FontEntry));
        g_fontCount = 7;
    }
    FontEntry& e = g_fonts[g_fontCount++];
    e.px = s->fontPx;
    lstrcpynW(e.face, face, LF_FACESIZE);
    e.bold = s->bold;
    e.italic = s->italic;
    e.underline = s->underline;
    e.font = f;
    return f;
}

void TextInit(const wchar_t* face)
{
    lstrcpynW(g_face, face && *face ? face : L"Segoe UI", 64);
}

void TextShutdown()
{
    for (int i = 0; i < g_fontCount; i++) DeleteObject(g_fonts[i].font);
    g_fontCount = 0;
    if (g_measure) DeleteDC(g_measure);
    g_measure = nullptr;
}

// The text box at the anchor. Empty text still has one line height, for the caret.
static RECT TextBox(const Shape* s)
{
    RECT r = { s->pts[0].x, s->pts[0].y, s->pts[0].x + 1, s->pts[0].y + s->fontPx };
    if (!g_measure) g_measure = CreateCompatibleDC(nullptr);
    if (!g_measure) return r;
    HGDIOBJ old = SelectObject(g_measure, FontFor(s));
    TEXTMETRICW tm;
    if (GetTextMetricsW(g_measure, &tm)) r.bottom = r.top + tm.tmHeight;
    if (s->len) {
        RECT m = r;
        DrawTextW(g_measure, s->text, s->len, &m, DT_CALCRECT | DT_NOPREFIX | DT_LEFT | DT_TOP);
        if (m.right > r.right) r.right = m.right;
        if (m.bottom > r.bottom) r.bottom = m.bottom;
        // A trailing line break opens an empty line below.
        if (s->text[s->len - 1] == L'\n') r.bottom += tm.tmHeight;
    }
    SelectObject(g_measure, old);
    return r;
}

RECT TextCaretRect(const Shape* s)
{
    RECT box = TextBox(s);
    RECT caret = box;
    if (!g_measure) return caret;
    HGDIOBJ old = SelectObject(g_measure, FontFor(s));
    TEXTMETRICW tm = {};
    GetTextMetricsW(g_measure, &tm);
    int line = 0, start = 0;
    for (int i = 0; i < s->len; i++)
        if (s->text[i] == L'\n') { line++; start = i + 1; }
    SIZE ext = {};
    if (s->len > start) GetTextExtentPoint32W(g_measure, s->text + start, s->len - start, &ext);
    SelectObject(g_measure, old);
    int w = s->fontPx / 16 + 1;
    caret.left = box.left + ext.cx + 1;
    caret.right = caret.left + w;
    caret.top = box.top + line * tm.tmHeight;
    caret.bottom = caret.top + tm.tmHeight;
    return caret;
}

class TextTool : public ITool {
public:
    int Id() const override { return TOOL_TEXT; }
    const wchar_t* Name() const override { return L"Text"; }
    wchar_t Key() const override { return L'T'; }
    bool TakesText() const override { return true; }

    void DrawIcon(Canvas* c, float x, float y, float size, DWORD rgb) const override
    {
        float w = size * 0.07f;
        CanvasSegment(c, x + size * 0.26f, y + size * 0.26f, x + size * 0.74f, y + size * 0.26f, w);
        CanvasSegment(c, x + size * 0.5f, y + size * 0.26f, x + size * 0.5f, y + size * 0.76f, w);
        CanvasFill(c, rgb);
    }

    void Begin(Shape* s, POINT p) const override
    {
        // The click lands in the middle of the first line.
        ShapeAddPoint(s, POINT{ p.x, p.y - s->fontPx / 2 });
    }

    void Drag(Shape*, POINT) const override {}
    bool End(Shape*) const override { return true; }

    void Draw(const Shape* s, Canvas* c) const override
    {
        if (!s->len || !c->dc) return;
        RECT box = TextBox(s);
        int saved = SaveDC(c->dc);
        IntersectClipRect(c->dc, c->clip.left, c->clip.top, c->clip.right, c->clip.bottom);
        SelectObject(c->dc, FontFor(s));
        SetBkMode(c->dc, TRANSPARENT);
        SetTextColor(c->dc, RgbToColorref(s->color));
        DrawTextW(c->dc, s->text, s->len, &box, DT_NOPREFIX | DT_NOCLIP | DT_LEFT | DT_TOP);
        RestoreDC(c->dc, saved);
        GdiFlush();   // the next shape may write the pixels directly
    }

    RECT Bounds(const Shape* s) const override
    {
        RECT r = TextBox(s);
        InflateRect(&r, 2, 2);
        r.right += s->fontPx / 16 + 3;   // room for the caret
        if (s->italic) r.right += s->fontPx / 4;   // italic letters lean past the measured box
        return r;
    }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        RECT r = TextBox(s);
        InflateRect(&r, tol, tol);
        return PtInRect(&r, p) != FALSE;
    }
};

static const TextTool kText;
extern const ITool* const kTextTool = &kText;
