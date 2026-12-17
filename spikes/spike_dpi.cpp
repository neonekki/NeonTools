// Spike: one overlay window per monitor, physical pixels, per-monitor DPI awareness v2.
//
// For every monitor it creates a topmost popup that covers the whole monitor (taskbar
// included) and paints a test pattern where each pixel encodes its own (x, y). Then it:
//   1. checks window rect, client size and window DPI against the monitor,
//   2. grabs the screen with GDI and decodes every pixel: any scaling, offset or
//      uncovered area (for example the taskbar on top) shows up as mismatches,
//   3. moves the cursor to the 4 corners and the center of each monitor and checks that
//      WM_MOUSEMOVE reaches the right overlay with the right client coordinates.
// The overlays are visible for about 2 seconds. The cursor is restored at the end.
#include <windows.h>
#include <windowsx.h>
#include <shellscalingapi.h>
#include <dwmapi.h>
#include <stdio.h>
#include <stdlib.h>

struct Overlay {
    HMONITOR mon;
    RECT rc;
    int w, h;
    UINT dpi;
    HWND hwnd;
    DWORD* pattern;
    int dpiChanged;
};
static Overlay g_ov[16];
static int g_count;

static DWORD Encode(int x, int y)
{
    DWORD r = (DWORD)(x & 0xFF), g = (DWORD)(y & 0xFF);
    DWORD b = (DWORD)((((x >> 8) & 0xF) << 4) | ((y >> 8) & 0xF));
    return (r << 16) | (g << 8) | b;   // BGRA in memory
}

static BOOL CALLBACK EnumMon(HMONITOR m, HDC, LPRECT rc, LPARAM)
{
    if (g_count < 16) {
        Overlay& o = g_ov[g_count++];
        o.mon = m;
        o.rc = *rc;
        o.w = rc->right - rc->left;
        o.h = rc->bottom - rc->top;
        UINT dy;
        GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &o.dpi, &dy);
    }
    return TRUE;
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Overlay* o = (Overlay*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        if (o) {
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = o->w;
            bi.bmiHeader.biHeight = -o->h;
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            SetDIBitsToDevice(dc, 0, 0, o->w, o->h, 0, 0, 0, o->h, o->pattern, &bi, DIB_RGB_COLORS);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_DPICHANGED:
        // Physical-pixel design: ignore the suggested rect, the window keeps the monitor rect.
        if (o) o->dpiChanged++;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void Pump()
{
    MSG m;
    while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&m); DispatchMessageW(&m); }
}

// Moves the cursor and waits for WM_MOUSEMOVE. Returns the overlay index that got it.
static int ProbeCursor(POINT p, POINT* client)
{
    SetCursorPos(p.x, p.y);
    DWORD end = GetTickCount() + 400;
    while (GetTickCount() < end) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_MOUSEMOVE) {
                POINT c = { GET_X_LPARAM(m.lParam), GET_Y_LPARAM(m.lParam) };
                for (int i = 0; i < g_count; i++) {
                    if (g_ov[i].hwnd == m.hwnd) {
                        POINT exp = { p.x - g_ov[i].rc.left, p.y - g_ov[i].rc.top };
                        if (c.x == exp.x && c.y == exp.y) { *client = c; return i; }
                    }
                }
                *client = c;   // keep last seen, keep waiting for the exact one
            }
            DispatchMessageW(&m);
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
    }
    return -1;
}

int wmain()
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    EnumDisplayMonitors(nullptr, nullptr, EnumMon, 0);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
    wc.lpszClassName = L"PicoShotSpikeDpiOverlay";
    RegisterClassW(&wc);

    for (int i = 0; i < g_count; i++) {
        Overlay& o = g_ov[i];
        o.pattern = (DWORD*)malloc((size_t)o.w * o.h * 4);
        for (int y = 0; y < o.h; y++)
            for (int x = 0; x < o.w; x++) o.pattern[(size_t)y * o.w + x] = Encode(x, y);
        o.hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"", WS_POPUP,
                                 o.rc.left, o.rc.top, o.w, o.h, nullptr, nullptr, wc.hInstance, nullptr);
        SetWindowLongPtrW(o.hwnd, GWLP_USERDATA, (LONG_PTR)&o);
        // Disable the DWM open animation so the frame is final when we read it back.
        BOOL off = TRUE;
        DwmSetWindowAttribute(o.hwnd, DWMWA_TRANSITIONS_FORCEDISABLED, &off, sizeof(off));
    }
    POINT saved;
    GetCursorPos(&saved);
    for (int i = 0; i < g_count; i++) { ShowWindow(g_ov[i].hwnd, SW_SHOW); UpdateWindow(g_ov[i].hwnd); }
    for (int k = 0; k < 5; k++) { Pump(); DwmFlush(); }
    Sleep(150);
    Pump();

    int failures = 0;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    for (int i = 0; i < g_count; i++) {
        Overlay& o = g_ov[i];
        RECT wr, cr;
        GetWindowRect(o.hwnd, &wr);
        GetClientRect(o.hwnd, &cr);
        UINT wdpi = GetDpiForWindow(o.hwnd);
        bool rectOk = EqualRect(&wr, &o.rc) && cr.right == o.w && cr.bottom == o.h;
        wprintf(L"Monitor %d: rect (%ld,%ld) %dx%d, dpi %u (%u%%)\n", i, o.rc.left, o.rc.top, o.w, o.h, o.dpi, o.dpi * 100 / 96);
        wprintf(L"  window rect (%ld,%ld)-(%ld,%ld), client %ldx%ld, window dpi %u, WM_DPICHANGED %d: %ls\n",
                wr.left, wr.top, wr.right, wr.bottom, cr.right, cr.bottom, wdpi, o.dpiChanged,
                rectOk && wdpi == o.dpi ? L"OK" : L"MISMATCH");
        if (!(rectOk && wdpi == o.dpi)) failures++;

        // Pixel readback: decode every pixel of the monitor.
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = o.w;
        bi.bmiHeader.biHeight = -o.h;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, o.w, o.h, screen, o.rc.left, o.rc.top, SRCCOPY);
        GdiFlush();
        const DWORD* px = (const DWORD*)bits;
        long long exact = 0, loose = 0;
        RECT bad = { LONG_MAX, LONG_MAX, LONG_MIN, LONG_MIN };
        for (int y = 0; y < o.h; y++) {
            for (int x = 0; x < o.w; x++) {
                DWORD got = px[(size_t)y * o.w + x] & 0xFFFFFF, want = Encode(x, y);
                if (got == want) continue;
                exact++;
                int dr = abs((int)((got >> 16) & 0xFF) - (int)((want >> 16) & 0xFF));
                int dg = abs((int)((got >> 8) & 0xFF) - (int)((want >> 8) & 0xFF));
                int db = abs((int)(got & 0xFF) - (int)(want & 0xFF));
                if (dr > 2 || dg > 2 || db > 2) {
                    loose++;
                    if (x < bad.left) bad.left = x;
                    if (y < bad.top) bad.top = y;
                    if (x > bad.right) bad.right = x;
                    if (y > bad.bottom) bad.bottom = y;
                }
            }
        }
        long long total = (long long)o.w * o.h;
        wprintf(L"  pixel readback: %lld of %lld exact mismatches, %lld beyond +-2", exact, total, loose);
        if (loose) wprintf(L", bad area x %ld..%ld y %ld..%ld", bad.left, bad.right, bad.top, bad.bottom);
        wprintf(L": %ls\n", loose == 0 ? L"OK (1:1 physical pixels, full cover)" : L"MISMATCH");
        if (loose) failures++;
        SelectObject(mem, old);
        DeleteObject(bmp);

        // Cursor probes.
        POINT pts[5] = {
            { o.rc.left, o.rc.top }, { o.rc.right - 1, o.rc.top },
            { o.rc.left, o.rc.bottom - 1 }, { o.rc.right - 1, o.rc.bottom - 1 },
            { o.rc.left + o.w / 2, o.rc.top + o.h / 2 } };
        for (int k = 0; k < 5; k++) {
            POINT c = { -99999, -99999 }, now;
            int got = ProbeCursor(pts[k], &c);
            GetCursorPos(&now);
            bool ok = got == i;
            wprintf(L"  cursor (%ld,%ld): GetCursorPos (%ld,%ld), WM_MOUSEMOVE overlay %d client (%ld,%ld): %ls\n",
                    pts[k].x, pts[k].y, now.x, now.y, got, c.x, c.y, ok ? L"OK" : L"MISMATCH");
            if (!ok) failures++;
        }
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    SetCursorPos(saved.x, saved.y);
    for (int i = 0; i < g_count; i++) DestroyWindow(g_ov[i].hwnd);
    wprintf(L"RESULT: %d monitors, %d failures\n", g_count, failures);
    return failures ? 1 : 0;
}
