#include "tools/tool.h"
#include <math.h>
#include <stdlib.h>

static void* Grow(void* p, int bytes)
{
    HANDLE h = GetProcessHeap();
    return p ? HeapReAlloc(h, 0, p, bytes) : HeapAlloc(h, 0, bytes);
}

bool ShapeAddPoint(Shape* s, POINT p)
{
    if (s->count == s->cap) {
        int cap = s->cap ? s->cap * 2 : 16;
        POINT* n = (POINT*)Grow(s->pts, cap * (int)sizeof(POINT));
        if (!n) return false;
        s->pts = n;
        s->cap = cap;
    }
    s->pts[s->count++] = p;
    return true;
}

bool ShapeAppendText(Shape* s, const wchar_t* t, int n)
{
    if (s->len + n + 1 > s->textCap) {
        int cap = s->textCap ? s->textCap : 32;
        while (cap < s->len + n + 1) cap *= 2;
        wchar_t* p = (wchar_t*)Grow(s->text, cap * (int)sizeof(wchar_t));
        if (!p) return false;
        s->text = p;
        s->textCap = cap;
    }
    CopyMemory(s->text + s->len, t, n * sizeof(wchar_t));
    s->len += n;
    s->text[s->len] = 0;
    return true;
}

void ShapeBackspace(Shape* s)
{
    if (s->len <= 0) return;
    s->len--;
    // A surrogate pair goes as one character.
    if (s->len > 0 && s->text[s->len] >= 0xDC00 && s->text[s->len] <= 0xDFFF && s->text[s->len - 1] >= 0xD800 &&
        s->text[s->len - 1] <= 0xDBFF)
        s->len--;
    s->text[s->len] = 0;
}

bool ShapeCopy(Shape* dst, const Shape* src)
{
    *dst = *src;
    dst->pts = nullptr;
    dst->cap = dst->count = 0;
    dst->text = nullptr;
    dst->textCap = dst->len = 0;
    for (int i = 0; i < src->count; i++)
        if (!ShapeAddPoint(dst, src->pts[i])) { ShapeFree(dst); return false; }
    if (src->len && !ShapeAppendText(dst, src->text, src->len)) { ShapeFree(dst); return false; }
    return true;
}

void ShapeFree(Shape* s)
{
    HANDLE h = GetProcessHeap();
    if (s->pts) HeapFree(h, 0, s->pts);
    if (s->text) HeapFree(h, 0, s->text);
    ZeroMemory(s, sizeof(*s));
}

void ShapeOffset(Shape* s, int dx, int dy)
{
    for (int i = 0; i < s->count; i++) {
        s->pts[i].x += dx;
        s->pts[i].y += dy;
    }
    OffsetRect(&s->bounds, dx, dy);
}

void ShapeUpdate(Shape* s)
{
    const ITool* t = ToolById(s->tool);
    if (t) s->bounds = t->Bounds(s);
    else SetRectEmpty(&s->bounds);
}

float DistToSegment(float px, float py, float x0, float y0, float x1, float y1)
{
    float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
    float t = len2 > 0.0f ? ((px - x0) * dx + (py - y0) * dy) / len2 : 0.0f;
    t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
    float ex = px - (x0 + t * dx), ey = py - (y0 + t * dy);
    return sqrtf(ex * ex + ey * ey);
}

RECT InflatedBox(const POINT* pts, int n, int pad)
{
    RECT r = {};
    if (n <= 0) return r;
    r.left = r.right = pts[0].x;
    r.top = r.bottom = pts[0].y;
    for (int i = 1; i < n; i++) {
        if (pts[i].x < r.left) r.left = pts[i].x;
        if (pts[i].x > r.right) r.right = pts[i].x;
        if (pts[i].y < r.top) r.top = pts[i].y;
        if (pts[i].y > r.bottom) r.bottom = pts[i].y;
    }
    InflateRect(&r, pad, pad);
    r.right++;   // right and bottom exclusive
    r.bottom++;
    return r;
}

POINT SnapPoint(POINT from, POINT p, bool square)
{
    int dx = p.x - from.x, dy = p.y - from.y, ax = abs(dx), ay = abs(dy);
    int side = ax > ay ? ax : ay;
    if (!square) {
        if (ay * 1000LL < ax * 414LL) return POINT{ p.x, from.y };   // tan 22.5 degrees: halfway to the diagonal
        if (ax * 1000LL < ay * 414LL) return POINT{ from.x, p.y };
        side = (ax + ay) / 2;   // the point of the diagonal nearest to p
    }
    return POINT{ from.x + (dx < 0 ? -side : side), from.y + (dy < 0 ? -side : side) };
}
