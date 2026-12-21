#include "tools/doc.h"

static bool GrowArray(void** p, int* cap, int need, int elem)
{
    if (need <= *cap) return true;
    int n = *cap ? *cap * 2 : 16;
    while (n < need) n *= 2;
    HANDLE h = GetProcessHeap();
    void* q = *p ? HeapReAlloc(h, HEAP_ZERO_MEMORY, *p, (SIZE_T)n * elem) : HeapAlloc(h, HEAP_ZERO_MEMORY, (SIZE_T)n * elem);
    if (!q) return false;
    *p = q;
    *cap = n;
    return true;
}

static void EntryFree(HistEntry* e)
{
    ShapeFree(&e->before);
    ShapeFree(&e->after);
}

void DocFree(Doc* d)
{
    for (int i = 0; i < d->count; i++) ShapeFree(&d->shapes[i]);
    for (int i = 0; i < d->histCount; i++) EntryFree(&d->hist[i]);
    HANDLE h = GetProcessHeap();
    if (d->shapes) HeapFree(h, 0, d->shapes);
    if (d->hist) HeapFree(h, 0, d->hist);
    ZeroMemory(d, sizeof(*d));
}

static bool Insert(Doc* d, int index, const Shape* s)   // takes s by value
{
    if (!GrowArray((void**)&d->shapes, &d->cap, d->count + 1, sizeof(Shape))) return false;
    MoveMemory(&d->shapes[index + 1], &d->shapes[index], (d->count - index) * sizeof(Shape));
    d->shapes[index] = *s;
    d->count++;
    return true;
}

static void Remove(Doc* d, int index)
{
    ShapeFree(&d->shapes[index]);
    MoveMemory(&d->shapes[index], &d->shapes[index + 1], (d->count - index - 1) * sizeof(Shape));
    d->count--;
    ZeroMemory(&d->shapes[d->count], sizeof(Shape));
}

// Drops the redo tail and appends e. The entry owns its shapes from here on.
static bool Push(Doc* d, HistEntry* e)
{
    for (int i = d->histPos; i < d->histCount; i++) EntryFree(&d->hist[i]);
    d->histCount = d->histPos;
    if (!GrowArray((void**)&d->hist, &d->histCap, d->histCount + 1, sizeof(HistEntry))) {
        EntryFree(e);
        return false;
    }
    d->hist[d->histCount++] = *e;
    d->histPos = d->histCount;
    return true;
}

bool DocAdd(Doc* d, Shape* s)
{
    HistEntry e = {};
    e.kind = HIST_ADD;
    e.index = d->count;
    if (!ShapeCopy(&e.after, s) || !Insert(d, d->count, s)) {
        ShapeFree(&e.after);
        ShapeFree(s);
        return false;
    }
    ZeroMemory(s, sizeof(*s));
    if (!Push(d, &e)) return false;
    return true;
}

bool DocDelete(Doc* d, int index)
{
    if (index < 0 || index >= d->count) return false;
    HistEntry e = {};
    e.kind = HIST_DELETE;
    e.index = index;
    if (!ShapeCopy(&e.before, &d->shapes[index])) return false;
    Remove(d, index);
    return Push(d, &e);
}

bool DocModify(Doc* d, int index, Shape* before)
{
    HistEntry e = {};
    e.kind = HIST_MODIFY;
    e.index = index;
    e.before = *before;
    ZeroMemory(before, sizeof(*before));
    if (!ShapeCopy(&e.after, &d->shapes[index])) {
        ShapeFree(&e.before);
        return false;
    }
    return Push(d, &e);
}

bool DocCanUndo(const Doc* d) { return d->histPos > 0; }
bool DocCanRedo(const Doc* d) { return d->histPos < d->histCount; }

static void Dirty(RECT* dirty, const RECT& r)
{
    UnionRect(dirty, dirty, &r);
}

// Puts a copy of src at index, replacing what is there when replace is set.
static bool Place(Doc* d, int index, const Shape* src, bool replace, RECT* dirty)
{
    Shape copy;
    if (!ShapeCopy(&copy, src)) return false;
    if (replace) {
        Dirty(dirty, d->shapes[index].bounds);
        ShapeFree(&d->shapes[index]);
        d->shapes[index] = copy;
    } else if (!Insert(d, index, &copy)) {
        ShapeFree(&copy);
        return false;
    }
    Dirty(dirty, copy.bounds);
    return true;
}

bool DocUndo(Doc* d, RECT* dirty)
{
    if (!DocCanUndo(d)) return false;
    HistEntry* e = &d->hist[d->histPos - 1];
    if (e->kind == HIST_ADD) {
        Dirty(dirty, d->shapes[e->index].bounds);
        Remove(d, e->index);
    } else if (!Place(d, e->index, &e->before, e->kind == HIST_MODIFY, dirty)) {
        return false;
    }
    d->histPos--;
    return true;
}

bool DocRedo(Doc* d, RECT* dirty)
{
    if (!DocCanRedo(d)) return false;
    HistEntry* e = &d->hist[d->histPos];
    if (e->kind == HIST_DELETE) {
        Dirty(dirty, d->shapes[e->index].bounds);
        Remove(d, e->index);
    } else if (!Place(d, e->index, &e->after, e->kind == HIST_MODIFY, dirty)) {
        return false;
    }
    d->histPos++;
    return true;
}

int DocHitTest(const Doc* d, POINT p, int tolerance)
{
    for (int i = d->count - 1; i >= 0; i--) {
        const Shape* s = &d->shapes[i];
        const ITool* t = ToolById(s->tool);
        RECT b = s->bounds;
        InflateRect(&b, tolerance, tolerance);
        if (t && PtInRect(&b, p) && t->HitTest(s, p, tolerance)) return i;
    }
    return -1;
}
