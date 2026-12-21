#include "core/winlist.h"
#include <dwmapi.h>

struct EnumCtx {
    WindowItem* out;
    int max;
    int count;
    RECT bounds;
};

static bool ClassIs(HWND hwnd, const wchar_t* name)
{
    wchar_t cls[64];
    return GetClassNameW(hwnd, cls, 64) && !lstrcmpW(cls, name);
}

static BOOL CALLBACK EnumProc(HWND hwnd, LPARAM lp)
{
    EnumCtx* c = (EnumCtx*)lp;
    if (c->count >= c->max) return FALSE;
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd)) return TRUE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;

    // Click-through windows (game and GPU overlays) would cover everything under them.
    LONG ex = GetWindowLongW(hwnd, GWL_EXSTYLE);
    if (ex & WS_EX_TRANSPARENT) return TRUE;
    if (ex & WS_EX_LAYERED) {
        BYTE alpha = 255;
        DWORD flags = 0;
        if (GetLayeredWindowAttributes(hwnd, nullptr, &alpha, &flags) && (flags & LWA_ALPHA) && alpha == 0)
            return TRUE;
    }
    // The desktop: hovering it selects nothing.
    if (ClassIs(hwnd, L"Progman") || ClassIs(hwnd, L"WorkerW")) return TRUE;

    RECT rc;
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &rc, sizeof(rc))) && !GetWindowRect(hwnd, &rc))
        return TRUE;
    RECT clipped;
    if (!IntersectRect(&clipped, &rc, &c->bounds)) return TRUE;
    c->out[c->count++].rc = clipped;
    return TRUE;
}

int WindowsEnumerate(WindowItem* out, int max, RECT bounds)
{
    EnumCtx ctx = { out, max, 0, bounds };
    EnumWindows(EnumProc, (LPARAM)&ctx);   // z-order, topmost first
    return ctx.count;
}

int WindowsHitTest(const WindowItem* items, int count, POINT p)
{
    for (int i = 0; i < count; i++)
        if (PtInRect(&items[i].rc, p)) return i;
    return -1;
}
