#include "tools/render.h"
#include "tools/effect.h"

namespace {

// FNV-1a, 64 bit.
unsigned long long Mix(unsigned long long h, const void* p, SIZE_T n)
{
    const BYTE* b = (const BYTE*)p;
    for (SIZE_T i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ULL;
    return h;
}

// What a blur reads: the screen from base with shapes[0..count) drawn over it.
class LayeredSource : public PixelSource {
public:
    const PixelSource* base;
    const Shape* shapes;
    int count;
    unsigned long long rev;

    // area: the blur's bounds. The revision covers the shapes that touch it.
    LayeredSource(const PixelSource* b, const Shape* s, int n, const RECT& area) : base(b), shapes(s), count(n)
    {
        unsigned long long h = 14695981039346656037ULL;
        unsigned long long br = base->Revision();
        h = Mix(h, &base, sizeof(base));
        h = Mix(h, &br, sizeof(br));
        h = Mix(h, &count, sizeof(count));
        for (int i = 0; i < count; i++) {
            const Shape& sh = shapes[i];
            RECT t;
            if (!IntersectRect(&t, &sh.bounds, &area)) continue;
            h = Mix(h, &i, sizeof(i));
            h = Mix(h, &sh.tool, sizeof(sh.tool));
            h = Mix(h, &sh.color, sizeof(sh.color));
            h = Mix(h, &sh.width, sizeof(sh.width));
            h = Mix(h, &sh.fontPx, sizeof(sh.fontPx));
            h = Mix(h, sh.face, sizeof(sh.face));
            h = Mix(h, &sh.bold, sizeof(sh.bold));
            h = Mix(h, &sh.italic, sizeof(sh.italic));
            h = Mix(h, &sh.underline, sizeof(sh.underline));
            h = Mix(h, &sh.filled, sizeof(sh.filled));
            h = Mix(h, &sh.effect, sizeof(sh.effect));
            h = Mix(h, &sh.count, sizeof(sh.count));
            if (sh.pts) h = Mix(h, sh.pts, (SIZE_T)sh.count * sizeof(POINT));
            h = Mix(h, &sh.len, sizeof(sh.len));
            if (sh.text) h = Mix(h, sh.text, (SIZE_T)sh.len * sizeof(wchar_t));
        }
        rev = h ? h : 1;
    }

    void Read(const RECT& r, DWORD* out) const override
    {
        base->Read(r, out);
        bool any = false;
        RECT t;
        for (int i = 0; i < count && !any; i++) any = IntersectRect(&t, &shapes[i].bounds, &r) != FALSE;
        if (!any) return;
        int w = r.right - r.left, h = r.bottom - r.top;
        SIZE_T n = (SIZE_T)w * h;
        HDC dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = w;
        bi.bmiHeader.biHeight = -h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bmp = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        BYTE* mask = n <= 0x7FFFFFFF ? (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, n) : nullptr;
        bool drawn = false;
        if (bmp && mask) {
            HGDIOBJ old = SelectObject(dc, bmp);
            CopyMemory(bits, out, n * sizeof(DWORD));
            SetViewportOrgEx(dc, -r.left, -r.top, nullptr);
            Canvas c;
            if (CanvasInit(&c, (DWORD*)bits, w, r.left, r.top, r, dc, mask, (int)n)) {
                c.source = base;
                DrawShapes(shapes, count, &c);
                GdiFlush();
                CopyMemory(out, bits, n * sizeof(DWORD));
                drawn = true;
            }
            SelectObject(dc, old);
        }
        // Out of memory: grey, so what the blur should hide does not show sharp.
        if (!drawn)
            for (SIZE_T i = 0; i < n; i++) out[i] = 0x808080;
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        if (mask) HeapFree(GetProcessHeap(), 0, mask);
    }

    RECT Bounds() const override { return base->Bounds(); }
    unsigned long long Revision() const override { return rev; }
};

}   // namespace

void DrawShapeOver(const Shape* s, const Shape* below, int count, Canvas* c)
{
    const ITool* tool = ToolById(s->tool);
    if (!tool) return;
    if (s->tool != TOOL_BLUR || !c->source || count <= 0) {
        tool->Draw(s, c);
        return;
    }
    LayeredSource src(c->source, below, count, s->bounds);
    const PixelSource* keep = c->source;
    c->source = &src;
    tool->Draw(s, c);
    c->source = keep;
}

void DrawShapes(const Shape* shapes, int count, Canvas* c)
{
    RECT t;
    for (int i = 0; i < count; i++)
        if (IntersectRect(&t, &shapes[i].bounds, &c->clip)) DrawShapeOver(&shapes[i], shapes, i, c);
}

// The image before any annotation is drawn, for the blur tool: a copy of the part under
// blur shapes, because the image itself changes band by band while shapes are drawn.
// DrawShapes adds the shapes under each blur on top of it.
class CopySource : public PixelSource {
public:
    RECT image;          // the whole image, virtual-screen pixels
    RECT rc;             // the copied part
    DWORD* px;
    void Read(const RECT& r, DWORD* out) const override
    {
        int w = r.right - r.left;
        ZeroMemory(out, (SIZE_T)w * (r.bottom - r.top) * sizeof(DWORD));
        RECT part;
        if (!px || !IntersectRect(&part, &r, &rc)) return;
        int cw = rc.right - rc.left;
        for (int y = part.top; y < part.bottom; y++)
            CopyMemory(out + (SIZE_T)(y - r.top) * w + (part.left - r.left),
                       px + (SIZE_T)(y - rc.top) * cw + (part.left - rc.left),
                       (SIZE_T)(part.right - part.left) * sizeof(DWORD));
    }
    RECT Bounds() const override { return image; }
};

static const int kRows = 256;

bool RenderShapes(const Shape* shapes, int count, Image* img, POINT origin)
{
    if (count <= 0) return true;
    int w = img->w;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) return false;
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -kRows;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    HBITMAP band = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    int maskCap = w * kRows;
    BYTE* mask = (BYTE*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, maskCap);
    if (!band || !mask) {
        if (band) DeleteObject(band);
        if (mask) HeapFree(GetProcessHeap(), 0, mask);
        DeleteDC(dc);
        return false;
    }
    HGDIOBJ old = SelectObject(dc, band);
    DWORD* px = (DWORD*)bits;

    CopySource src = {};
    SetRect(&src.image, origin.x, origin.y, origin.x + w, origin.y + img->h);
    for (int i = 0; i < count; i++) {
        RECT t;
        if (shapes[i].tool == TOOL_BLUR && IntersectRect(&t, &shapes[i].bounds, &src.image))
            UnionRect(&src.rc, &src.rc, &t);
    }
    bool ok = true;
    if (!IsRectEmpty(&src.rc)) {
        int cw = src.rc.right - src.rc.left, ch = src.rc.bottom - src.rc.top;
        src.px = (DWORD*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)cw * ch * sizeof(DWORD));
        if (src.px) {
            for (int y = 0; y < ch; y++)
                CopyMemory(src.px + (SIZE_T)y * cw,
                           img->px + (SIZE_T)(src.rc.top - origin.y + y) * w + (src.rc.left - origin.x),
                           (SIZE_T)cw * sizeof(DWORD));
        } else {
            ok = false;   // blur shapes are drawn as grey boxes; nothing under them shows
        }
    }
    for (int top = 0; top < img->h; top += kRows) {
        int rows = img->h - top < kRows ? img->h - top : kRows;
        RECT clip = { origin.x, origin.y + top, origin.x + w, origin.y + top + rows };
        bool any = false;
        for (int i = 0; i < count && !any; i++) {
            RECT t;
            any = IntersectRect(&t, &shapes[i].bounds, &clip) != FALSE;
        }
        if (!any) continue;
        GdiFlush();
        CopyMemory(px, img->px + (SIZE_T)top * w, (SIZE_T)rows * w * 4);
        SetViewportOrgEx(dc, -clip.left, -clip.top, nullptr);
        Canvas c;
        CanvasInit(&c, px, w, clip.left, clip.top, clip, dc, mask, maskCap);
        c.source = src.px ? &src : nullptr;
        DrawShapes(shapes, count, &c);
        GdiFlush();
        DWORD* dst = img->px + (SIZE_T)top * w;
        for (int i = 0; i < rows * w; i++) dst[i] = px[i] | 0xFF000000;   // GDI text clears alpha
    }
    SelectObject(dc, old);
    DeleteObject(band);
    DeleteDC(dc);
    HeapFree(GetProcessHeap(), 0, mask);
    if (src.px) HeapFree(GetProcessHeap(), 0, src.px);
    EffectReset();
    return ok;
}
