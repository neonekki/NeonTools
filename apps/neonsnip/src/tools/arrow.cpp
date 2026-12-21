// Arrow: drag from tail to head. The head grows with the stroke width.
#include "tools/tool.h"
#include <math.h>

struct ArrowGeo {
    float tx, ty, hx, hy;     // tail and tip, pixel centers
    float bx, by;             // where the shaft meets the head
    float head[6];            // triangle
};

static ArrowGeo Geometry(const Shape* s)
{
    ArrowGeo g;
    g.tx = s->pts[0].x + 0.5f;
    g.ty = s->pts[0].y + 0.5f;
    g.hx = s->pts[1].x + 0.5f;
    g.hy = s->pts[1].y + 0.5f;
    float dx = g.hx - g.tx, dy = g.hy - g.ty, len = sqrtf(dx * dx + dy * dy);
    float L = s->width * 3.0f + 8.0f;   // head length
    if (L > len) L = len;
    float ux = len > 0 ? dx / len : 1.0f, uy = len > 0 ? dy / len : 0.0f;
    float half = L * 0.55f;
    float baseX = g.hx - ux * L, baseY = g.hy - uy * L;
    g.head[0] = g.hx;
    g.head[1] = g.hy;
    g.head[2] = baseX - uy * half;
    g.head[3] = baseY + ux * half;
    g.head[4] = baseX + uy * half;
    g.head[5] = baseY - ux * half;
    // The shaft stops inside the head so its round cap never pokes past the tip.
    g.bx = g.hx - ux * L * 0.6f;
    g.by = g.hy - uy * L * 0.6f;
    return g;
}

class ArrowTool : public ITool {
public:
    int Id() const override { return TOOL_ARROW; }
    const wchar_t* Name() const override { return L"Arrow"; }
    wchar_t Key() const override { return L'A'; }

    void DrawIcon(Canvas* c, float x, float y, float size, DWORD rgb) const override
    {
        CanvasSegment(c, x + size * 0.24f, y + size * 0.76f, x + size * 0.62f, y + size * 0.38f, size * 0.06f);
        float head[6] = { x + size * 0.78f, y + size * 0.22f, x + size * 0.46f, y + size * 0.32f,
                          x + size * 0.68f, y + size * 0.54f };
        CanvasPolygon(c, head, 3);
        CanvasFill(c, rgb);
    }

    void Begin(Shape* s, POINT p) const override
    {
        ShapeAddPoint(s, p);
        ShapeAddPoint(s, p);
    }

    void Drag(Shape* s, POINT p) const override { s->pts[1] = p; }

    bool End(Shape* s) const override
    {
        int dx = s->pts[1].x - s->pts[0].x, dy = s->pts[1].y - s->pts[0].y;
        return dx * dx + dy * dy >= 9;
    }

    void Draw(const Shape* s, Canvas* c) const override
    {
        ArrowGeo g = Geometry(s);
        CanvasSegment(c, g.tx, g.ty, g.bx, g.by, s->width * 0.5f);
        CanvasPolygon(c, g.head, 3);
        CanvasFill(c, s->color);
    }

    RECT Bounds(const Shape* s) const override
    {
        int pad = (int)(s->width * 3.0f * 0.55f) + 8 + s->width / 2 + 2;
        return InflatedBox(s->pts, 2, pad);
    }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        ArrowGeo g = Geometry(s);
        float x = p.x + 0.5f, y = p.y + 0.5f;
        if (DistToSegment(x, y, g.tx, g.ty, g.hx, g.hy) <= s->width * 0.5f + tol) return true;
        float cx = (g.head[0] + g.head[2] + g.head[4]) / 3.0f, cy = (g.head[1] + g.head[3] + g.head[5]) / 3.0f;
        float dx = x - cx, dy = y - cy;
        float r = s->width * 1.5f + 4.0f + tol;
        return dx * dx + dy * dy <= r * r;
    }

    int Handles(const Shape* s, POINT* out) const override
    {
        out[0] = s->pts[0];
        out[1] = s->pts[1];
        return 2;
    }

    void MoveHandle(Shape* s, int h, POINT p) const override { s->pts[h] = p; }
};

static const ArrowTool kArrow;
extern const ITool* const kArrowTool = &kArrow;
