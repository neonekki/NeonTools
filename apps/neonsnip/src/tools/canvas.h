// Anti-aliased drawing into a 32-bit BGRX pixel buffer, in virtual-screen pixels.
//
// Each shape is built as a coverage mask first (the maximum coverage of its parts), then
// blended once in one color. A stroke made of many segments therefore has no darker spots
// where segments overlap. Coverage comes from the distance of each pixel center to the
// shape edge, so edges are smooth at any angle. No GDI+ or Direct2D is loaded.
#pragma once
#include <windows.h>

// The captured screen pixels under the annotations, for effects that read them (blur tool).
class PixelSource {
public:
    // Copies the pixels of r (virtual-screen) into out, r's width per row. Pixels the
    // source does not hold are black. Alpha is undefined.
    virtual void Read(const RECT& r, DWORD* out) const = 0;
    // The part of the screen that ends up in the image: the selection. Effects read only
    // inside it, so the overlay and the export (which has only the crop) agree.
    virtual RECT Bounds() const = 0;
    // Changes whenever Read would return other pixels for the same rectangle. The effect
    // cache keys on it together with the source's address.
    virtual unsigned long long Revision() const { return 0; }
};

struct Canvas {
    DWORD* px;          // pixel of virtual-screen point (ox, oy)
    int stride;         // pixels per row
    int ox, oy;
    RECT clip;          // virtual-screen pixels; nothing outside is touched
    HDC dc;             // DC on the same pixels, viewport set for virtual-screen pixels; for text. May be null
    BYTE* mask;         // scratch covering the clip given to CanvasInit, all zero between shapes
    int maskX, maskY, maskW;
    RECT used;          // part of the mask written since the last CanvasFill
    const PixelSource* source;   // screen pixels for the blur tool; null where none is available
};

// Sets up c. mask must hold (clip width * clip height) bytes and be zeroed. Returns false
// when the clip is empty or larger than maskCap.
bool CanvasInit(Canvas* c, DWORD* px, int stride, int ox, int oy, RECT clip, HDC dc, BYTE* mask, int maskCap);

// Shrinks the clip to clip ∩ r. Returns false when nothing is left.
bool CanvasClip(Canvas* c, const RECT& r);

// Coverage builders. Coordinates are pixel edges: the pixel (x, y) spans x..x+1, its center is x+0.5.
void CanvasSegment(Canvas* c, float x0, float y0, float x1, float y1, float halfWidth);   // round caps
void CanvasDisc(Canvas* c, float cx, float cy, float r);
void CanvasPolygon(Canvas* c, const float* xy, int n);                                     // convex, any winding
void CanvasRoundRect(Canvas* c, float l, float t, float r, float b, float radius);         // filled
void CanvasRectStroke(Canvas* c, float l, float t, float r, float b, float halfWidth);     // square corners,
                                                                                           // centered on the edges
// Blends the built coverage in color (0xRRGGBB) at alpha 0..255, then clears the mask.
void CanvasFill(Canvas* c, DWORD rgb, int alpha = 255);
// Same, with the color of each pixel taken from img, which holds the virtual-screen
// rectangle imgRect. Coverage outside imgRect is cleared without drawing.
void CanvasFillImage(Canvas* c, const DWORD* img, const RECT& imgRect);

DWORD HsvToRgb(float h, float s, float v);                 // 0..360, 0..1, 0..1 to 0xRRGGBB
void RgbToHsv(DWORD rgb, float* h, float* s, float* v);

inline DWORD RgbToColorref(DWORD rgb)
{
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}
