#include "tools/canvas.h"
#include <math.h>

static inline float Clamp01(float v)
{
    return v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
}

static inline float Minf(float a, float b) { return a < b ? a : b; }
static inline float Maxf(float a, float b) { return a > b ? a : b; }

bool CanvasInit(Canvas* c, DWORD* px, int stride, int ox, int oy, RECT clip, HDC dc, BYTE* mask, int maskCap)
{
    ZeroMemory(c, sizeof(*c));
    int w = clip.right - clip.left, h = clip.bottom - clip.top;
    if (w <= 0 || h <= 0 || (long long)w * h > maskCap) return false;
    c->px = px;
    c->stride = stride;
    c->ox = ox;
    c->oy = oy;
    c->clip = clip;
    c->dc = dc;
    c->mask = mask;
    c->maskX = clip.left;
    c->maskY = clip.top;
    c->maskW = w;
    SetRectEmpty(&c->used);
    return true;
}

bool CanvasClip(Canvas* c, const RECT& r)
{
    return IntersectRect(&c->clip, &c->clip, &r) != FALSE;
}

// The pixel range of a float box, clipped. Returns false when empty.
static bool Range(Canvas* c, float l, float t, float r, float b, RECT* out)
{
    RECT box = { (LONG)floorf(l), (LONG)floorf(t), (LONG)ceilf(r), (LONG)ceilf(b) };
    if (!IntersectRect(out, &box, &c->clip)) return false;
    UnionRect(&c->used, &c->used, out);
    return true;
}

static inline void Put(Canvas* c, int x, int y, float cov)
{
    BYTE v = (BYTE)(cov * 255.0f + 0.5f);
    BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (x - c->maskX)];
    if (v > *m) *m = v;
}

void CanvasSegment(Canvas* c, float x0, float y0, float x1, float y1, float hw)
{
    float pad = hw + 1.0f;
    RECT r;
    if (!Range(c, Minf(x0, x1) - pad, Minf(y0, y1) - pad, Maxf(x0, x1) + pad, Maxf(y0, y1) + pad, &r)) return;
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    float inv = len2 > 0.0f ? 1.0f / len2 : 0.0f;
    bool narrow = fabsf(dy) > 0.01f;
    float reach = narrow ? pad * sqrtf(len2) / fabsf(dy) + 1.0f : 0.0f;
    for (int y = r.top; y < r.bottom; y++) {
        float py = y + 0.5f - y0;
        // Only the pixels near the endless line through both ends can be covered.
        int xl = r.left, xr = r.right;
        if (narrow) {
            float mid = x0 + py * dx / dy;
            xl = (int)Minf(Maxf(floorf(mid - reach), (float)xl), (float)xr);
            xr = (int)Maxf(Minf(ceilf(mid + reach), (float)xr), (float)xl);
        }
        for (int x = xl; x < xr; x++) {
            float px = x + 0.5f - x0;
            float t = Clamp01((px * dx + py * dy) * inv);
            float ex = px - t * dx, ey = py - t * dy;
            float cov = hw + 0.5f - sqrtf(ex * ex + ey * ey);
            if (cov > 0.0f) Put(c, x, y, cov > 1.0f ? 1.0f : cov);
        }
    }
}

void CanvasDisc(Canvas* c, float cx, float cy, float r)
{
    CanvasSegment(c, cx, cy, cx, cy, r);
}

void CanvasPolygon(Canvas* c, const float* xy, int n)
{
    if (n < 3 || n > 16) return;
    float nx[16], ny[16], off[16];
    float l = xy[0], t = xy[1], r = xy[0], b = xy[1], cx = 0, cy = 0;
    for (int i = 0; i < n; i++) {
        l = Minf(l, xy[2 * i]);
        r = Maxf(r, xy[2 * i]);
        t = Minf(t, xy[2 * i + 1]);
        b = Maxf(b, xy[2 * i + 1]);
        cx += xy[2 * i];
        cy += xy[2 * i + 1];
    }
    cx /= n;
    cy /= n;
    for (int i = 0; i < n; i++) {
        float ax = xy[2 * i], ay = xy[2 * i + 1];
        float bx = xy[2 * ((i + 1) % n)], by = xy[2 * ((i + 1) % n) + 1];
        float ex = by - ay, ey = ax - bx;
        float len = sqrtf(ex * ex + ey * ey);
        if (len <= 0.0f) { nx[i] = ny[i] = 0.0f; off[i] = 1e9f; continue; }   // a zero-length edge never limits
        ex /= len;
        ey /= len;
        if (ex * (cx - ax) + ey * (cy - ay) > 0.0f) { ex = -ex; ey = -ey; }   // normals point outward
        nx[i] = ex;
        ny[i] = ey;
        off[i] = ex * ax + ey * ay;
    }
    RECT rr;
    if (!Range(c, l - 1.0f, t - 1.0f, r + 1.0f, b + 1.0f, &rr)) return;
    for (int y = rr.top; y < rr.bottom; y++) {
        float py = y + 0.5f;
        for (int x = rr.left; x < rr.right; x++) {
            float px = x + 0.5f, sd = -1e9f;
            for (int i = 0; i < n; i++) sd = Maxf(sd, nx[i] * px + ny[i] * py - off[i]);
            float cov = 0.5f - sd;
            if (cov > 0.0f) Put(c, x, y, cov > 1.0f ? 1.0f : cov);
        }
    }
}

void CanvasRoundRect(Canvas* c, float l, float t, float r, float b, float radius)
{
    RECT rr;
    if (r <= l || b <= t || !Range(c, l - 1.0f, t - 1.0f, r + 1.0f, b + 1.0f, &rr)) return;
    float cx = (l + r) * 0.5f, cy = (t + b) * 0.5f, hx = (r - l) * 0.5f, hy = (b - t) * 0.5f;
    float rad = Minf(radius, Minf(hx, hy));
    for (int y = rr.top; y < rr.bottom; y++) {
        float qy = fabsf(y + 0.5f - cy) - (hy - rad);
        for (int x = rr.left; x < rr.right; x++) {
            float qx = fabsf(x + 0.5f - cx) - (hx - rad);
            float ox = Maxf(qx, 0.0f), oy = Maxf(qy, 0.0f);
            float sd = sqrtf(ox * ox + oy * oy) + Minf(Maxf(qx, qy), 0.0f) - rad;
            float cov = 0.5f - sd;
            if (cov > 0.0f) Put(c, x, y, cov > 1.0f ? 1.0f : cov);
        }
    }
}

// Exact area of the pixel at x..x+1 inside lo..hi.
static inline float Span(int x, float lo, float hi)
{
    return Clamp01(Minf(x + 1.0f, hi) - Maxf((float)x, lo));
}

void CanvasRectStroke(Canvas* c, float l, float t, float r, float b, float hw)
{
    if (r < l) { float s = l; l = r; r = s; }
    if (b < t) { float s = t; t = b; b = s; }
    float ol = l - hw, ot = t - hw, orr = r + hw, ob = b + hw;
    float il = l + hw, it = t + hw, ir = r - hw, ib = b - hw;
    bool hollow = ir > il && ib > it;
    RECT rr;
    if (!Range(c, ol, ot, orr, ob, &rr)) return;
    int holeL = (int)Maxf(ceilf(il), (float)rr.left), holeR = (int)floorf(ir);
    for (int y = rr.top; y < rr.bottom; y++) {
        float oy = Span(y, ot, ob), iy = hollow ? Span(y, it, ib) : 0.0f;
        bool hole = iy == 1.0f && holeR > holeL;
        for (int x = rr.left; x < rr.right; x++) {
            if (hole && x == holeL) {   // nothing is drawn between the two sides
                x = holeR - 1;
                continue;
            }
            float cov = Span(x, ol, orr) * oy;
            if (hollow) cov -= Span(x, il, ir) * iy;
            if (cov > 0.0f) Put(c, x, y, cov);
        }
    }
}

static inline bool Empty8(const BYTE* m)
{
    return *(const UNALIGNED unsigned long long*)m == 0;
}

void CanvasFill(Canvas* c, DWORD rgb, int alpha)
{
    RECT u = c->used;
    if (IsRectEmpty(&u)) return;
    int sr = (rgb >> 16) & 0xFF, sg = (rgb >> 8) & 0xFF, sb = rgb & 0xFF;
    for (int y = u.top; y < u.bottom; y++) {
        BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (u.left - c->maskX)];
        DWORD* d = &c->px[(y - c->oy) * c->stride + (u.left - c->ox)];
        for (int x = u.left; x < u.right; x++, m++, d++) {
            int v = *m;
            if (!v) {
                if (u.right - x >= 8 && Empty8(m)) x += 7, m += 7, d += 7;
                continue;
            }
            *m = 0;
            int a = (v * alpha + 127) / 255, na = 255 - a;
            DWORD p = *d;
            int dr = (p >> 16) & 0xFF, dg = (p >> 8) & 0xFF, db = p & 0xFF;
            dr = (dr * na + sr * a + 127) / 255;
            dg = (dg * na + sg * a + 127) / 255;
            db = (db * na + sb * a + 127) / 255;
            *d = (p & 0xFF000000) | (dr << 16) | (dg << 8) | db;
        }
    }
    SetRectEmpty(&c->used);
}

void CanvasFillImage(Canvas* c, const DWORD* img, const RECT& imgRect)
{
    RECT u = c->used;
    if (IsRectEmpty(&u)) return;
    int iw = imgRect.right - imgRect.left;
    for (int y = u.top; y < u.bottom; y++) {
        BYTE* m = &c->mask[(y - c->maskY) * c->maskW + (u.left - c->maskX)];
        DWORD* d = &c->px[(y - c->oy) * c->stride + (u.left - c->ox)];
        bool rowIn = y >= imgRect.top && y < imgRect.bottom;
        for (int x = u.left; x < u.right; x++, m++, d++) {
            int v = *m;
            if (!v) {
                if (u.right - x >= 8 && Empty8(m)) x += 7, m += 7, d += 7;
                continue;
            }
            *m = 0;
            if (!rowIn || x < imgRect.left || x >= imgRect.right) continue;
            DWORD s = img[(SIZE_T)(y - imgRect.top) * iw + (x - imgRect.left)];
            int na = 255 - v;
            DWORD p = *d;
            int dr = (((p >> 16) & 0xFF) * na + ((s >> 16) & 0xFF) * v + 127) / 255;
            int dg = (((p >> 8) & 0xFF) * na + ((s >> 8) & 0xFF) * v + 127) / 255;
            int db = ((p & 0xFF) * na + (s & 0xFF) * v + 127) / 255;
            *d = (p & 0xFF000000) | (dr << 16) | (dg << 8) | db;
        }
    }
    SetRectEmpty(&c->used);
}

DWORD HsvToRgb(float h, float s, float v)
{
    while (h >= 360.0f) h -= 360.0f;
    while (h < 0.0f) h += 360.0f;
    float c = v * s, hp = h / 60.0f;
    float x = c * (1.0f - fabsf(fmodf(hp, 2.0f) - 1.0f));
    float r = 0, g = 0, b = 0;
    int sector = (int)hp;
    if (sector == 0) { r = c; g = x; }
    else if (sector == 1) { r = x; g = c; }
    else if (sector == 2) { g = c; b = x; }
    else if (sector == 3) { g = x; b = c; }
    else if (sector == 4) { r = x; b = c; }
    else { r = c; b = x; }
    float m = v - c;
    auto B = [&](float f) { int i = (int)((f + m) * 255.0f + 0.5f); return (DWORD)(i < 0 ? 0 : i > 255 ? 255 : i); };
    return (B(r) << 16) | (B(g) << 8) | B(b);
}

void RgbToHsv(DWORD rgb, float* h, float* s, float* v)
{
    float r = ((rgb >> 16) & 0xFF) / 255.0f, g = ((rgb >> 8) & 0xFF) / 255.0f, b = (rgb & 0xFF) / 255.0f;
    float mx = r > g ? (r > b ? r : b) : (g > b ? g : b);
    float mn = r < g ? (r < b ? r : b) : (g < b ? g : b);
    float d = mx - mn;
    float hue = 0;
    if (d > 0) {
        if (mx == r) hue = 60.0f * fmodf((g - b) / d, 6.0f);
        else if (mx == g) hue = 60.0f * ((b - r) / d + 2.0f);
        else hue = 60.0f * ((r - g) / d + 4.0f);
        if (hue < 0) hue += 360.0f;
    }
    *h = hue;
    *s = mx > 0 ? d / mx : 0;
    *v = mx;
}
