// Pen: a freehand stroke with round caps. The path is smoothed a little at the release.
#include "tools/tool.h"

class PenTool : public ITool {
public:
    int Id() const override { return TOOL_PEN; }
    const wchar_t* Name() const override { return L"Pen"; }
    wchar_t Key() const override { return L'P'; }

    void DrawIcon(Canvas* c, float x, float y, float size, DWORD rgb) const override
    {
        float w = size * 0.09f;
        CanvasSegment(c, x + size * 0.78f, y + size * 0.22f, x + size * 0.36f, y + size * 0.64f, w * 1.6f);
        CanvasFill(c, rgb);
        float tip[6] = { x + size * 0.30f, y + size * 0.58f, x + size * 0.42f, y + size * 0.70f,
                         x + size * 0.20f, y + size * 0.80f };
        CanvasPolygon(c, tip, 3);
        CanvasFill(c, rgb);
    }

    void Begin(Shape* s, POINT p) const override { ShapeAddPoint(s, p); }

    void Drag(Shape* s, POINT p) const override
    {
        const POINT& last = s->pts[s->count - 1];
        if (last.x != p.x || last.y != p.y) ShapeAddPoint(s, p);
    }

    bool End(Shape* s) const override
    {
        // Two passes of a 1-2-1 average over the inner points; the ends stay where they are.
        for (int pass = 0; pass < 2 && s->count > 2; pass++) {
            POINT prev = s->pts[0];
            for (int i = 1; i < s->count - 1; i++) {
                POINT cur = s->pts[i];
                s->pts[i].x = (prev.x + 2 * cur.x + s->pts[i + 1].x + 2) / 4;
                s->pts[i].y = (prev.y + 2 * cur.y + s->pts[i + 1].y + 2) / 4;
                prev = cur;
            }
        }
        return s->count > 0;
    }

    void Draw(const Shape* s, Canvas* c) const override
    {
        float hw = s->width * 0.5f;
        if (s->count == 1) {
            CanvasDisc(c, s->pts[0].x + 0.5f, s->pts[0].y + 0.5f, hw);
        } else {
            for (int i = 1; i < s->count; i++)
                CanvasSegment(c, s->pts[i - 1].x + 0.5f, s->pts[i - 1].y + 0.5f, s->pts[i].x + 0.5f,
                              s->pts[i].y + 0.5f, hw);
        }
        CanvasFill(c, s->color);
    }

    RECT Bounds(const Shape* s) const override { return InflatedBox(s->pts, s->count, s->width / 2 + 2); }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        float limit = s->width * 0.5f + tol;
        for (int i = 0; i < s->count; i++) {
            const POINT& a = s->pts[i > 0 ? i - 1 : 0];
            const POINT& b = s->pts[i];
            if (DistToSegment((float)p.x, (float)p.y, (float)a.x, (float)a.y, (float)b.x, (float)b.y) <= limit)
                return true;
        }
        return false;
    }
};

static const PenTool kPen;
extern const ITool* const kPenTool = &kPen;
