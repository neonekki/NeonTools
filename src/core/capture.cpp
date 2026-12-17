#include "core/capture.h"
#include <shellscalingapi.h>

bool ImageAlloc(Image* img, int w, int h)
{
    img->w = img->h = 0;
    img->px = nullptr;
    img->dib = nullptr;
    if (w <= 0 || h <= 0) return false;
    // VirtualAlloc gives zeroed pages and returns them to Windows on free.
    img->px = (DWORD*)VirtualAlloc(nullptr, (SIZE_T)w * h * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!img->px) return false;
    img->w = w;
    img->h = h;
    return true;
}

void ImageFree(Image* img)
{
    if (img->dib) DeleteObject(img->dib);
    else if (img->px) VirtualFree(img->px, 0, MEM_RELEASE);
    img->px = nullptr;
    img->dib = nullptr;
    img->w = img->h = 0;
}

void FramesFree(MonitorFrame* frames, int count)
{
    for (int i = 0; i < count; i++) ImageFree(&frames[i].img);
}

// ---- GDI backend ----

struct EnumCtx {
    MonitorFrame* out;
    int max;
    int count;
};

static BOOL CALLBACK EnumMon(HMONITOR mon, HDC, LPRECT rc, LPARAM lp)
{
    EnumCtx* c = (EnumCtx*)lp;
    if (c->count >= c->max) return FALSE;
    MonitorFrame& f = c->out[c->count++];
    ZeroMemory(&f, sizeof(f));
    f.rc = *rc;
    UINT dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &f.dpi, &dy))) f.dpi = 96;
    MONITORINFO mi = { sizeof(mi) };
    f.primary = GetMonitorInfoW(mon, &mi) && (mi.dwFlags & MONITORINFOF_PRIMARY);
    return TRUE;
}

static void DrawCursor(HDC mem, const RECT& rc)
{
    CURSORINFO ci = { sizeof(ci) };
    if (!GetCursorInfo(&ci) || !(ci.flags & CURSOR_SHOWING) || !ci.hCursor) return;
    if (ci.ptScreenPos.x < rc.left || ci.ptScreenPos.x >= rc.right ||
        ci.ptScreenPos.y < rc.top || ci.ptScreenPos.y >= rc.bottom) return;
    ICONINFO ii;
    if (!GetIconInfo(ci.hCursor, &ii)) return;
    DrawIconEx(mem, ci.ptScreenPos.x - (int)ii.xHotspot - rc.left, ci.ptScreenPos.y - (int)ii.yHotspot - rc.top,
               ci.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
}

static bool Before(const MonitorFrame& a, const MonitorFrame& b)
{
    if (a.primary != b.primary) return a.primary;
    if (a.rc.left != b.rc.left) return a.rc.left < b.rc.left;
    return a.rc.top < b.rc.top;
}

static void SortMonitors(MonitorFrame* f, int n)
{
    for (int i = 1; i < n; i++)   // insertion sort: at most 16 entries
        for (int j = i; j > 0 && Before(f[j], f[j - 1]); j--) {
            MonitorFrame t = f[j];
            f[j] = f[j - 1];
            f[j - 1] = t;
        }
}

class GdiCapture : public ICaptureBackend {
public:
    int GrabAll(MonitorFrame* out, int max, bool includeCursor) override
    {
        EnumCtx ctx = { out, max, 0 };
        EnumDisplayMonitors(nullptr, nullptr, EnumMon, (LPARAM)&ctx);
        SortMonitors(out, ctx.count);
        HDC screen = GetDC(nullptr);
        HDC mem = CreateCompatibleDC(screen);
        int ok = 0;
        for (int i = 0; i < ctx.count; i++) {
            MonitorFrame& f = out[i];
            int w = f.rc.right - f.rc.left, h = f.rc.bottom - f.rc.top;
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = w;
            bi.bmiHeader.biHeight = -h;   // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            void* bits = nullptr;
            HBITMAP dib = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
            if (!dib) continue;
            HGDIOBJ old = SelectObject(mem, dib);
            // CAPTUREBLT includes layered windows (tooltips, menus, some app overlays).
            BOOL blt = BitBlt(mem, 0, 0, w, h, screen, f.rc.left, f.rc.top, SRCCOPY | CAPTUREBLT);
            if (blt && includeCursor) DrawCursor(mem, f.rc);
            SelectObject(mem, old);
            if (!blt) {
                DeleteObject(dib);
                continue;
            }
            f.img.w = w;
            f.img.h = h;
            f.img.px = (DWORD*)bits;
            f.img.dib = dib;
            if (ok != i) out[ok] = f;
            ok++;
        }
        DeleteDC(mem);
        ReleaseDC(nullptr, screen);
        return ok;
    }
};

ICaptureBackend* GdiCaptureBackend()
{
    static GdiCapture gdi;
    return &gdi;
}

// ---- crop ----

bool FramesCrop(const MonitorFrame* frames, int count, RECT r, Image* out)
{
    if (!ImageAlloc(out, r.right - r.left, r.bottom - r.top)) return false;
    for (int i = 0; i < count; i++) {
        const MonitorFrame& f = frames[i];
        RECT part;
        if (!IntersectRect(&part, &r, &f.rc)) continue;
        int w = part.right - part.left;
        for (int y = part.top; y < part.bottom; y++) {
            const DWORD* src = f.img.px + (size_t)(y - f.rc.top) * f.img.w + (part.left - f.rc.left);
            DWORD* dst = out->px + (size_t)(y - r.top) * out->w + (part.left - r.left);
            CopyMemory(dst, src, (size_t)w * 4);
        }
    }
    size_t n = (size_t)out->w * out->h;
    for (size_t i = 0; i < n; i++) out->px[i] |= 0xFF000000u;
    return true;
}

int FramesBestMonitor(const MonitorFrame* frames, int count, RECT r)
{
    int best = 0;
    long long bestArea = -1;
    for (int i = 0; i < count; i++) {
        RECT part;
        long long area = 0;
        if (IntersectRect(&part, &r, &frames[i].rc))
            area = (long long)(part.right - part.left) * (part.bottom - part.top);
        if (area > bestArea) { bestArea = area; best = i; }
    }
    return best + 1;
}
