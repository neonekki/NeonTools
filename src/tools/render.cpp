#include "tools/render.h"
#include "tools/effect.h"

// The image before any annotation is drawn, for the blur tool: a copy of the part under
// blur shapes, because the image itself changes band by band while shapes are drawn.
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
        for (int i = 0; i < count; i++) {
            RECT t;
            const ITool* tool = ToolById(shapes[i].tool);
            if (tool && IntersectRect(&t, &shapes[i].bounds, &clip)) tool->Draw(&shapes[i], &c);
        }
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
