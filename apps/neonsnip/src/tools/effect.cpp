#include "tools/effect.h"
#include "common/settings.h"

namespace {

struct Entry {
    const PixelSource* src;
    const void* owner;
    RECT r;
    POINT grid;
    int mode, strength;
    unsigned long long rev;
    DWORD* px;
    SIZE_T cap;          // pixels allocated
    unsigned stamp;      // last use, for eviction
    bool busy;           // its source's Read is running; a nested EffectGet must not take it
};

const int kEntries = 8;
Entry g_cache[kEntries];
unsigned g_clock;

// Blocks start at -gx, -gy, so the first row and column of blocks may be cut.
void Pixelate(DWORD* px, int w, int h, int block, int gx, int gy)
{
    for (int y0 = -(gy % block); y0 < h; y0 += block) {
        int by = y0 < 0 ? 0 : y0, bh = (y0 + block < h ? y0 + block : h) - by;
        for (int x0 = -(gx % block); x0 < w; x0 += block) {
            int bx = x0 < 0 ? 0 : x0, bw = (x0 + block < w ? x0 + block : w) - bx;
            unsigned long long r = 0, g = 0, b = 0;
            for (int y = by; y < by + bh; y++) {
                const DWORD* row = px + (SIZE_T)y * w + bx;
                for (int x = 0; x < bw; x++) {
                    r += (row[x] >> 16) & 0xFF;
                    g += (row[x] >> 8) & 0xFF;
                    b += row[x] & 0xFF;
                }
            }
            unsigned long long n = (unsigned long long)bw * bh;
            DWORD c = (DWORD)(((r + n / 2) / n) << 16 | ((g + n / 2) / n) << 8 | ((b + n / 2) / n));
            for (int y = by; y < by + bh; y++) {
                DWORD* row = px + (SIZE_T)y * w + bx;
                for (int x = 0; x < bw; x++) row[x] = c;
            }
        }
    }
}

// One box pass of radius rad along a line of n pixels, step apart in src, into the
// contiguous dst. Pixels past either end repeat the end pixel.
void BoxLine(const DWORD* src, int step, DWORD* dst, int n, int rad)
{
    int r = 0, g = 0, b = 0, win = 2 * rad + 1;
    // sum / win, rounded, as a multiply: about a quarter less time than dividing. Exact while win < 4096.
    const unsigned long long inv = ((1ULL << 32) + win - 1) / win;
    auto avg = [&](int sum) { return (DWORD)((sum + win / 2) * inv >> 32); };
    auto at = [&](int i) { return src[(SIZE_T)(i < 0 ? 0 : i >= n ? n - 1 : i) * step]; };
    for (int i = -rad; i <= rad; i++) {
        DWORD c = at(i);
        r += (c >> 16) & 0xFF;
        g += (c >> 8) & 0xFF;
        b += c & 0xFF;
    }
    for (int i = 0; i < n; i++) {
        dst[i] = avg(r) << 16 | avg(g) << 8 | avg(b);
        DWORD add = at(i + rad + 1), sub = at(i - rad);
        r += (int)((add >> 16) & 0xFF) - (int)((sub >> 16) & 0xFF);
        g += (int)((add >> 8) & 0xFF) - (int)((sub >> 8) & 0xFF);
        b += (int)(add & 0xFF) - (int)(sub & 0xFF);
    }
}

bool Blur(DWORD* px, int w, int h, int radius)
{
    int n = w > h ? w : h;
    DWORD* line = (DWORD*)HeapAlloc(GetProcessHeap(), 0, (SIZE_T)n * sizeof(DWORD));
    if (!line) return false;
    for (int pass = 0; pass < 3; pass++) {
        for (int y = 0; y < h; y++) {
            DWORD* row = px + (SIZE_T)y * w;
            BoxLine(row, 1, line, w, radius);
            CopyMemory(row, line, (SIZE_T)w * sizeof(DWORD));
        }
        for (int x = 0; x < w; x++) {
            BoxLine(px + x, w, line, h, radius);
            for (int y = 0; y < h; y++) px[(SIZE_T)y * w + x] = line[y];
        }
    }
    HeapFree(GetProcessHeap(), 0, line);
    return true;
}

}   // namespace

bool EffectApply(DWORD* px, int w, int h, int mode, int strength, int gx, int gy)
{
    if (w <= 0 || h <= 0) return true;
    if (strength < 1) strength = 1;
    if (mode == BLUR_GAUSSIAN) return Blur(px, w, h, strength / 2 > 0 ? strength / 2 : 1);
    Pixelate(px, w, h, strength, gx < 0 ? 0 : gx, gy < 0 ? 0 : gy);
    return true;
}

const DWORD* EffectGet(const PixelSource* src, RECT r, POINT grid, int mode, int strength, const void* owner)
{
    int w = r.right - r.left, h = r.bottom - r.top;
    if (!src || w <= 0 || h <= 0) return nullptr;
    g_clock++;
    unsigned long long rev = src->Revision();
    Entry *slot = nullptr, *mine = nullptr;
    for (Entry& e : g_cache) {
        if (e.busy) continue;
        if (e.px && e.src == src && e.rev == rev && EqualRect(&e.r, &r) && e.grid.x == grid.x &&
            e.grid.y == grid.y && e.mode == mode && e.strength == strength) {
            e.stamp = g_clock;
            return e.px;
        }
        if (owner && e.owner == owner && e.src == src) mine = &e;
        if (!slot || (slot->px && (!e.px || e.stamp < slot->stamp))) slot = &e;   // a free slot wins, else the oldest
    }
    if (!slot) return nullptr;   // every entry is filling a blur under this one
    if (mine) slot = mine;
    SIZE_T need = (SIZE_T)w * h;
    if (slot->cap < need) {
        if (slot->px) HeapFree(GetProcessHeap(), 0, slot->px);
        slot->px = (DWORD*)HeapAlloc(GetProcessHeap(), 0, need * sizeof(DWORD));
        slot->cap = slot->px ? need : 0;
        if (!slot->px) return nullptr;
    }
    slot->src = nullptr;   // not a valid result until Read and the effect are done
    slot->busy = true;
    src->Read(r, slot->px);
    slot->busy = false;
    slot->src = src;
    slot->owner = owner;
    slot->rev = rev;
    slot->r = r;
    slot->grid = grid;
    slot->mode = mode;
    slot->strength = strength;
    slot->stamp = g_clock;
    if (!EffectApply(slot->px, w, h, mode, strength, r.left - grid.x, r.top - grid.y)) {
        slot->src = nullptr;   // not a valid result; the buffer stays for reuse
        SetRectEmpty(&slot->r);
        return nullptr;
    }
    return slot->px;
}

void EffectReset()
{
    for (Entry& e : g_cache) {
        if (e.px) HeapFree(GetProcessHeap(), 0, e.px);
        ZeroMemory(&e, sizeof(e));
    }
}
