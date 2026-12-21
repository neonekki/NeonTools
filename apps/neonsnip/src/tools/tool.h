// Annotation objects and the tools that make them.
//
// A Shape is one annotation, stored as vectors in virtual-screen pixels until export. Each
// tool is one file implementing ITool and one line in the registry (registry.cpp). The
// Select tool has no shapes of its own and lives in the overlay.
#pragma once
#include <windows.h>
#include "common/settings.h"
#include "tools/canvas.h"

// The text format bar's values: what the next text gets and what a restyle applies.
struct TextStyle {
    wchar_t face[LF_FACESIZE];   // font family, empty for [annotation] font
    int size;                    // text height in pixels at 100% scaling
    bool bold, italic, underline;
};

struct Shape {
    int tool;           // TOOL_* from settings.h
    DWORD color;        // 0xRRGGBB
    int width;          // stroke width in physical pixels
    int fontPx;         // text height in physical pixels
    wchar_t face[LF_FACESIZE];   // text font family, empty for [annotation] font
    bool bold, italic, underline;   // text only
    bool filled;
    int effect;         // blur tool: BLUR_PIXELATE or BLUR_GAUSSIAN; width holds the strength
    POINT* pts;         // meaning depends on the tool: pen path, two corners, tail and head, text anchor
    int count, cap;
    wchar_t* text;      // text tool only, zero-terminated
    int len, textCap;
    RECT bounds;        // everything Draw touches; kept current by ShapeUpdate
};

bool ShapeAddPoint(Shape* s, POINT p);
bool ShapeAppendText(Shape* s, const wchar_t* t, int n);
void ShapeBackspace(Shape* s);
bool ShapeCopy(Shape* dst, const Shape* src);   // deep copy; dst must be free
void ShapeFree(Shape* s);
void ShapeOffset(Shape* s, int dx, int dy);
void ShapeUpdate(Shape* s);                     // recomputes bounds

class ITool {
public:
    virtual int Id() const = 0;
    virtual const wchar_t* Name() const = 0;    // tooltip, also the settings.ini name
    virtual wchar_t Key() const = 0;            // keyboard shortcut, an upper-case letter
    // Toolbar icon centered in a box of size px at (x, y).
    virtual void DrawIcon(Canvas* c, float x, float y, float size, DWORD rgb) const = 0;

    // Making a shape: Begin at the press, Drag on every move, End at the release. End
    // returns false when the shape is empty and should be dropped.
    virtual void Begin(Shape* s, POINT p) const = 0;
    virtual void Drag(Shape* s, POINT p) const = 0;
    virtual bool End(Shape* s) const = 0;

    virtual void Draw(const Shape* s, Canvas* c) const = 0;
    virtual RECT Bounds(const Shape* s) const = 0;
    virtual bool HitTest(const Shape* s, POINT p, int tolerance) const = 0;

    // Resize handles for the Select tool. Shapes without handles can only be moved.
    virtual int Handles(const Shape*, POINT*) const { return 0; }
    virtual void MoveHandle(Shape*, int, POINT) const {}

    // Text tools take typed characters after Begin, until the overlay commits the shape.
    virtual bool TakesText() const { return false; }
};

const int kMaxHandles = 4;

// Registry. ToolById returns null for ids without a tool (TOOL_SELECT).
const ITool* ToolById(int id);
int ToolCount();
const ITool* ToolAt(int i);   // toolbar order

// Font for text shapes, from [annotation] font. Call once before any text is drawn.
void ToolsInit(const Settings* s);
void ToolsShutdown();

// Where the text caret goes: after the last character of a text shape.
RECT TextCaretRect(const Shape* s);

// Shared geometry helpers for tools.
float DistToSegment(float px, float py, float x0, float y0, float x1, float y1);
RECT InflatedBox(const POINT* pts, int n, int pad);
// p moved so that from..p is horizontal, vertical or diagonal; with square, the diagonal of a square.
POINT SnapPoint(POINT from, POINT p, bool square);
