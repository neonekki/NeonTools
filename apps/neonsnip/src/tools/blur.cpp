// Blur: drag a rectangle; what is under it is pixelated or blurred ([annotation]
// blur_mode and blur_strength). c->source holds the screen with the earlier annotations
// drawn in (DrawShapes), so paint, boxes and text under a blur are blurred with it.
#include "tools/tool.h"
#include "tools/effect.h"

static RECT Box(const Shape* s)   // inclusive corners as a right/bottom exclusive rectangle
{
    POINT a = s->pts[0], b = s->pts[s->count > 1 ? 1 : 0];
    RECT r = { a.x < b.x ? a.x : b.x, a.y < b.y ? a.y : b.y, (a.x > b.x ? a.x : b.x) + 1,
               (a.y > b.y ? a.y : b.y) + 1 };
    return r;
}

class BlurTool : public ITool {
public:
    int Id() const override { return TOOL_BLUR; }
    const wchar_t* Name() const override { return L"Blur"; }
    wchar_t Key() const override { return L'U'; }

    // A 3 x 3 checker of squares: what pixelated content looks like.
    void DrawIcon(Canvas* c, float x, float y, float size, DWORD rgb) const override
    {
        float cell = size * 0.2f, x0 = x + size * 0.2f, y0 = y + size * 0.2f;
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++) {
                if ((i + j) % 2) continue;
                float l = x0 + j * cell, t = y0 + i * cell;
                CanvasRoundRect(c, l, t, l + cell, t + cell, 0.0f);
            }
        CanvasFill(c, rgb);
        CanvasRectStroke(c, x0, y0, x0 + 3 * cell, y0 + 3 * cell, size * 0.03f);
        CanvasFill(c, rgb, 160);
    }

    void Begin(Shape* s, POINT p) const override
    {
        ShapeAddPoint(s, p);
        ShapeAddPoint(s, p);
    }

    void Drag(Shape* s, POINT p) const override { s->pts[1] = p; }

    bool End(Shape* s) const override
    {
        return s->count == 2 && s->pts[0].x != s->pts[1].x && s->pts[0].y != s->pts[1].y;
    }

    void Draw(const Shape* s, Canvas* c) const override
    {
        RECT box = Box(s), r = box, u;
        if (c->source) {
            RECT b = c->source->Bounds();
            if (!IntersectRect(&r, &box, &b)) return;   // nothing of it is in the image
        }
        if (!IntersectRect(&u, &r, &c->clip)) return;
        const DWORD* e = EffectGet(c->source, r, POINT{ box.left, box.top }, s->effect, s->width, s->pts);
        if (!e) {
            // No source, or out of memory: cover the area so nothing under it shows.
            CanvasRoundRect(c, (float)u.left, (float)u.top, (float)u.right, (float)u.bottom, 0.0f);
            CanvasFill(c, 0x808080);
            return;
        }
        int w = r.right - r.left;
        for (int y = u.top; y < u.bottom; y++) {
            const DWORD* sp = e + (SIZE_T)(y - r.top) * w + (u.left - r.left);
            DWORD* d = &c->px[(y - c->oy) * c->stride + (u.left - c->ox)];
            for (int x = u.left; x < u.right; x++, d++, sp++) *d = (*d & 0xFF000000) | (*sp & 0x00FFFFFF);
        }
    }

    RECT Bounds(const Shape* s) const override { return Box(s); }

    bool HitTest(const Shape* s, POINT p, int tol) const override
    {
        RECT r = Box(s);
        InflateRect(&r, tol, tol);
        return PtInRect(&r, p) != FALSE;
    }

    int Handles(const Shape* s, POINT* out) const override
    {
        RECT r = Box(s);
        out[0] = POINT{ r.left, r.top };
        out[1] = POINT{ r.right - 1, r.top };
        out[2] = POINT{ r.right - 1, r.bottom - 1 };
        out[3] = POINT{ r.left, r.bottom - 1 };
        return 4;
    }

    void MoveHandle(Shape* s, int h, POINT p) const override
    {
        RECT r = Box(s);
        POINT opposite[4] = { { r.right - 1, r.bottom - 1 }, { r.left, r.bottom - 1 }, { r.left, r.top },
                              { r.right - 1, r.top } };
        s->pts[0] = opposite[h];
        s->pts[1] = p;
    }
};

static const BlurTool kBlur;
extern const ITool* const kBlurTool = &kBlur;
