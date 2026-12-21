// The annotation document: the shapes in drawing order plus the undo history. Every change
// goes through DocAdd, DocDelete or DocModify so that it can be undone.
#pragma once
#include "tools/tool.h"

enum { HIST_ADD = 0, HIST_DELETE, HIST_MODIFY };

struct HistEntry {
    int kind;
    int index;
    Shape before;       // HIST_DELETE, HIST_MODIFY
    Shape after;        // HIST_ADD, HIST_MODIFY
};

struct Doc {
    Shape* shapes;
    int count, cap;
    HistEntry* hist;
    int histCount, histCap;
    int histPos;        // entries before histPos are done; from histPos on they can be redone
};

void DocFree(Doc* d);

// Takes ownership of s (s is zeroed). Returns false when out of memory; s is freed then.
bool DocAdd(Doc* d, Shape* s);
bool DocDelete(Doc* d, int index);
// Records that shapes[index] changed from before (a copy taken before the change; the
// document takes ownership of it).
bool DocModify(Doc* d, int index, Shape* before);

bool DocCanUndo(const Doc* d);
bool DocCanRedo(const Doc* d);
// Undo and redo add the area they changed to *dirty (virtual-screen pixels).
bool DocUndo(Doc* d, RECT* dirty);
bool DocRedo(Doc* d, RECT* dirty);

// Topmost shape whose outline is within tolerance of p, -1 if none.
int DocHitTest(const Doc* d, POINT p, int tolerance);
