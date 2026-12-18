#include "app/toast.h"
#include <dwmapi.h>
#include <shlobj.h>
#include "common/log.h"

static const wchar_t kClass[] = L"PicoShotToast";
static const UINT WM_TOAST_CLOSE = WM_APP + 1;   // sent by a new capture: hide now
static const UINT_PTR kTimerFade = 1, kTimerLife = 2;
static const int kFadeSteps = 6, kFadeMs = 20;

struct Toast {
    HWND hwnd;
    HBITMAP thumb;
    int thumbW, thumbH;
    wchar_t title[64];
    wchar_t name[MAX_PATH];
    wchar_t path[MAX_PATH];
    UINT dpi;
    int alphaStep;       // fade position 0..kFadeSteps
    bool fadingOut;
    bool hover;
};

static int g_open;

static int Sc(const Toast* t, int px)
{
    return MulDiv(px, (int)t->dpi, 96);
}

// A copy of img scaled to fit maxW x maxH, HALFTONE filtered.
static HBITMAP MakeThumb(const Image* img, int maxW, int maxH, int* outW, int* outH)
{
    if (!img || !img->px || img->w <= 0 || img->h <= 0) return nullptr;
    double k = (double)maxW / img->w;
    if (img->h * k > maxH) k = (double)maxH / img->h;
    if (k > 1) k = 1;
    int w = (int)(img->w * k + 0.5), h = (int)(img->h * k + 0.5);
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    ReleaseDC(nullptr, screen);
    if (!dc || !bmp) {
        if (bmp) DeleteObject(bmp);
        if (dc) DeleteDC(dc);
        return nullptr;
    }
    HGDIOBJ old = SelectObject(dc, bmp);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = img->w;
    bi.bmiHeader.biHeight = -img->h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchDIBits(dc, 0, 0, w, h, 0, 0, img->w, img->h, img->px, &bi, DIB_RGB_COLORS, SRCCOPY);
    SelectObject(dc, old);
    DeleteDC(dc);
    *outW = w;
    *outH = h;
    return bmp;
}

static HFONT Font(const Toast* t, int px, int weight)
{
    return CreateFontW(-Sc(t, px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
}

static void Paint(Toast* t, HDC dc)
{
    RECT rc;
    GetClientRect(t->hwnd, &rc);
    HBRUSH back = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(dc, &rc, back);
    DeleteObject(back);
    HBRUSH edge = CreateSolidBrush(t->hover ? RGB(0x5A, 0x5A, 0x60) : RGB(0x3A, 0x3A, 0x3E));
    FrameRect(dc, &rc, edge);
    DeleteObject(edge);
    int pad = Sc(t, 12), x = pad;
    if (t->thumb) {
        HDC mem = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(mem, t->thumb);
        int y = (rc.bottom - t->thumbH) / 2;
        BitBlt(dc, x, y, t->thumbW, t->thumbH, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteDC(mem);
        x += t->thumbW + pad;
    }
    SetBkMode(dc, TRANSPARENT);
    HFONT title = Font(t, 14, FW_SEMIBOLD), detail = Font(t, 12, FW_NORMAL);
    HGDIOBJ oldFont = SelectObject(dc, title);
    SetTextColor(dc, RGB(0xF2, 0xF2, 0xF2));
    bool two = t->name[0] != 0;
    int mid = rc.bottom / 2;
    RECT tr = { x, two ? mid - Sc(t, 20) : 0, rc.right - pad, two ? mid : rc.bottom };
    DrawTextW(dc, t->title, -1, &tr, DT_SINGLELINE | DT_BOTTOM | DT_END_ELLIPSIS | DT_NOPREFIX |
                                         (two ? 0 : DT_VCENTER));
    if (two) {
        SelectObject(dc, detail);
        SetTextColor(dc, RGB(0xA8, 0xA8, 0xAE));
        RECT nr = { x, mid + Sc(t, 2), rc.right - pad, mid + Sc(t, 22) };
        DrawTextW(dc, t->name, -1, &nr, DT_SINGLELINE | DT_TOP | DT_PATH_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(dc, oldFont);
    DeleteObject(title);
    DeleteObject(detail);
}

void ShowInFolder(const wchar_t* path)
{
    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
    HRESULT hr = pidl ? SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0) : E_FAIL;
    if (pidl) ILFree(pidl);
    if (FAILED(hr)) LogError(L"toast: could not open the folder of %s (0x%08lX)", path, (unsigned long)hr);
    if (SUCCEEDED(co)) CoUninitialize();
}

static void StartFadeOut(Toast* t)
{
    if (t->fadingOut) return;
    t->fadingOut = true;
    KillTimer(t->hwnd, kTimerLife);
    SetTimer(t->hwnd, kTimerFade, kFadeMs, nullptr);
}

static LRESULT CALLBACK ToastProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Toast* t = (Toast*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
    case WM_NCCREATE: {
        t = (Toast*)((CREATESTRUCTW*)lp)->lpCreateParams;
        t->hwnd = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)t);
        break;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        Paint(t, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, t && t->path[0] ? IDC_HAND : IDC_ARROW));
        return TRUE;
    case WM_MOUSEMOVE:
        if (t && !t->hover) {
            t->hover = true;   // stay while the pointer is on the toast
            KillTimer(hwnd, kTimerLife);
            TRACKMOUSEEVENT tme = { sizeof(tme), TME_LEAVE, hwnd, 0 };
            TrackMouseEvent(&tme);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSELEAVE:
        if (t) {
            t->hover = false;
            if (!t->fadingOut) SetTimer(hwnd, kTimerLife, 1000, nullptr);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (t && t->path[0]) ShowInFolder(t->path);
        DestroyWindow(hwnd);
        return 0;
    case WM_RBUTTONUP:
        DestroyWindow(hwnd);
        return 0;
    case WM_TIMER:
        if (!t) return 0;
        if (wp == kTimerLife) {
            StartFadeOut(t);
        } else if (wp == kTimerFade) {
            t->alphaStep += t->fadingOut ? -1 : 1;
            if (t->alphaStep <= 0) {
                DestroyWindow(hwnd);
                return 0;
            }
            if (t->alphaStep >= kFadeSteps) {
                t->alphaStep = kFadeSteps;
                KillTimer(hwnd, kTimerFade);
            }
            SetLayeredWindowAttributes(hwnd, 0, (BYTE)(245 * t->alphaStep / kFadeSteps), LWA_ALPHA);
        }
        return 0;
    case WM_TOAST_CLOSE:
        ShowWindow(hwnd, SW_HIDE);
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (t) {
            if (t->thumb) DeleteObject(t->thumb);
            HeapFree(GetProcessHeap(), 0, t);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        }
        // A close sent by another process runs inside GetMessage, which would then wait on;
        // a posted no-op wakes ToastRunUntilClosed so it sees that no toast is left.
        if (--g_open == 0) PostThreadMessageW(GetCurrentThreadId(), WM_NULL, 0, 0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool Register()
{
    static bool done;
    if (done) return true;
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = ToastProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kClass;
    done = RegisterClassExW(&wc) != 0;
    return done;
}

void ToastShow(const wchar_t* title, const wchar_t* path, const Image* img, RECT monitor, UINT dpi, int durationMs)
{
    if (!Register()) return;
    Toast* t = (Toast*)HeapAlloc(GetProcessHeap(), HEAP_ZERO_MEMORY, sizeof(Toast));
    if (!t) return;
    t->dpi = dpi ? dpi : 96;
    lstrcpynW(t->title, title, ARRAYSIZE(t->title));
    if (path && path[0]) {
        lstrcpynW(t->path, path, MAX_PATH);
        const wchar_t* slash = path;
        for (const wchar_t* p = path; *p; p++)
            if (*p == L'\\' || *p == L'/') slash = p + 1;
        lstrcpynW(t->name, slash, MAX_PATH);
    }
    t->thumb = MakeThumb(img, Sc(t, 96), Sc(t, 54), &t->thumbW, &t->thumbH);

    // Bottom right of the work area of that monitor.
    MONITORINFO mi = { sizeof(mi) };
    RECT work = monitor;
    HMONITOR mon = MonitorFromRect(&monitor, MONITOR_DEFAULTTONEAREST);
    if (mon && GetMonitorInfoW(mon, &mi)) work = mi.rcWork;
    int w = Sc(t, 340), h = Sc(t, 78), margin = Sc(t, 16);
    int x = work.right - margin - w, y = work.bottom - margin - h;

    HWND hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED, kClass,
                                L"PicoShot", WS_POPUP, x, y, w, h, nullptr, nullptr, GetModuleHandleW(nullptr), t);
    if (!hwnd) {
        if (t->thumb) DeleteObject(t->thumb);
        HeapFree(GetProcessHeap(), 0, t);
        LogError(L"toast: window failed (%lu)", GetLastError());
        return;
    }
    g_open++;
    DWORD round = 2;   // DWMWCP_ROUND on Windows 11; ignored on Windows 10
    DwmSetWindowAttribute(hwnd, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &round, sizeof(round));
    SetLayeredWindowAttributes(hwnd, 0, 0, LWA_ALPHA);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    SetTimer(hwnd, kTimerFade, kFadeMs, nullptr);
    SetTimer(hwnd, kTimerLife, (UINT)durationMs, nullptr);
    LogDebug(L"toast: \"%s\" at %d,%d %dx%d for %d ms", t->title, x, y, w, h, durationMs);
}

void ToastRunUntilClosed()
{
    MSG m;
    while (g_open > 0 && GetMessageW(&m, nullptr, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
}

void ToastCloseOthers()
{
    bool any = false;
    for (int i = 0; i < 8; i++) {   // one per earlier process at most; 8 is plenty
        HWND h = FindWindowW(kClass, nullptr);
        if (!h) break;
        DWORD_PTR r;
        if (!SendMessageTimeoutW(h, WM_TOAST_CLOSE, 0, 0, SMTO_ABORTIFHUNG, 200, &r)) break;
        any = true;
    }
    if (any) DwmFlush();   // the next composed frame no longer has the toast
}
