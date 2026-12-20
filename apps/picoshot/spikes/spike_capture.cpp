// Spike: GDI BitBlt versus DXGI Desktop Duplication, cold process, every monitor.
//
//   spike_capture info                          list monitors: rect, DPI, rotation, HDR
//   spike_capture bench <backend> <runs> <csv>  spawn <runs> fresh children, append CSV
//   spike_capture <backend> [--t0 q] [--out csv] [--run n]   one cold grab (child mode)
//
// <backend>: gdi (BitBlt SRCCOPY|CAPTUREBLT), gdi-nocb (BitBlt SRCCOPY only), dxgi.
// d3d11.dll and dxgi.dll are delay-loaded, so a GDI child never maps them.
// The parent stamps QueryPerformanceCounter before CreateProcess. The child reports how
// long it took to reach wmain and to finish grabbing, which is the floor of hotkey latency.
#include <windows.h>
#include <psapi.h>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>

static LARGE_INTEGER g_freq;
static double QpcMs(LONGLONG q) { return (double)q * 1000.0 / (double)g_freq.QuadPart; }
static LONGLONG Qpc() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }

struct Mon { RECT rc; int w, h; };
static Mon g_mons[16];
static int g_monCount;

static BOOL CALLBACK EnumMon(HMONITOR, HDC, LPRECT rc, LPARAM)
{
    if (g_monCount < 16) {
        Mon& m = g_mons[g_monCount++];
        m.rc = *rc;
        m.w = rc->right - rc->left;
        m.h = rc->bottom - rc->top;
    }
    return TRUE;
}

// True if every pixel has R=G=B=0 (alpha ignored).
static bool AllBlack(const BYTE* p, int w, int h, int pitch)
{
    for (int y = 0; y < h; y++) {
        const DWORD* row = (const DWORD*)(p + (size_t)y * pitch);
        for (int x = 0; x < w; x++) if (row[x] & 0x00FFFFFF) return false;
    }
    return true;
}

struct MonResult { int x, y, w, h; double grabMs; bool black; int rotation; int attempts; };
static MonResult g_res[16];
static int g_resCount;

static void GrabGdi(bool captureBlt)
{
    EnumDisplayMonitors(nullptr, nullptr, EnumMon, 0);
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    for (int i = 0; i < g_monCount; i++) {
        Mon& m = g_mons[i];
        LONGLONG t = Qpc();
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = m.w;
        bi.bmiHeader.biHeight = -m.h;   // top-down
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        void* bits = nullptr;
        HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, m.w, m.h, screen, m.rc.left, m.rc.top, SRCCOPY | (captureBlt ? CAPTUREBLT : 0));
        GdiFlush();
        SelectObject(mem, old);   // bitmap stays alive until exit, like a real frozen frame
        double ms = QpcMs(Qpc() - t);
        MonResult& r = g_res[g_resCount++];
        r = { m.rc.left, m.rc.top, m.w, m.h, ms, AllBlack((BYTE*)bits, m.w, m.h, m.w * 4), 1, 1 };
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
}

static double g_dxgiInitMs;

static void GrabDxgi()
{
    LONGLONG tInit = Qpc();
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) { wprintf(L"CreateDXGIFactory1 failed\n"); return; }
    g_dxgiInitMs = 0;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++) {
        ID3D11Device* dev = nullptr;
        ID3D11DeviceContext* ctx = nullptr;
        IDXGIOutput* out = nullptr;
        for (UINT o = 0; adapter->EnumOutputs(o, &out) != DXGI_ERROR_NOT_FOUND; o++) {
            LONGLONG t = Qpc();
            DXGI_OUTPUT_DESC od;
            out->GetDesc(&od);
            if (!od.AttachedToDesktop) continue;
            if (!dev) {
                HRESULT hr = D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                                               D3D11_SDK_VERSION, &dev, nullptr, &ctx);
                if (FAILED(hr)) { wprintf(L"D3D11CreateDevice failed 0x%08lx\n", hr); break; }
            }
            IDXGIOutput1* out1 = nullptr;
            out->QueryInterface(IID_PPV_ARGS(&out1));
            IDXGIOutputDuplication* dup = nullptr;
            HRESULT hr = out1->DuplicateOutput(dev, &dup);
            if (FAILED(hr)) { wprintf(L"DuplicateOutput failed 0x%08lx on %ls\n", hr, od.DeviceName); continue; }
            DXGI_OUTDUPL_DESC dd;
            dup->GetDesc(&dd);
            // A rotated output gives a texture in panel orientation, so size comes from the texture.
            int w = 0, h = 0;
            BYTE* cpu = nullptr;

            // The first frame normally carries the whole desktop. Retry a few times if it is empty.
            bool black = true;
            int attempts = 0;
            for (; attempts < 4 && black; ) {
                attempts++;
                IDXGIResource* res = nullptr;
                DXGI_OUTDUPL_FRAME_INFO fi;
                hr = dup->AcquireNextFrame(attempts == 1 ? 500 : 100, &fi, &res);
                if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
                if (FAILED(hr)) { wprintf(L"AcquireNextFrame failed 0x%08lx\n", hr); break; }
                ID3D11Texture2D* tex = nullptr;
                res->QueryInterface(IID_PPV_ARGS(&tex));
                D3D11_TEXTURE2D_DESC td;
                tex->GetDesc(&td);
                if (!cpu) {
                    w = (int)td.Width;
                    h = (int)td.Height;
                    cpu = (BYTE*)malloc((size_t)w * h * 4);
                    if (w != (int)dd.ModeDesc.Width || h != (int)dd.ModeDesc.Height)
                        wprintf(L"note: %ls texture %dx%d, mode %ux%u, rotation %d\n", od.DeviceName, w, h,
                                dd.ModeDesc.Width, dd.ModeDesc.Height, (int)dd.Rotation);
                }
                td.Usage = D3D11_USAGE_STAGING;
                td.BindFlags = 0;
                td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                td.MiscFlags = 0;
                ID3D11Texture2D* staging = nullptr;
                dev->CreateTexture2D(&td, nullptr, &staging);
                ctx->CopyResource(staging, tex);
                D3D11_MAPPED_SUBRESOURCE map;
                if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &map))) { wprintf(L"Map failed\n"); break; }
                for (int y = 0; y < h; y++) memcpy(cpu + (size_t)y * w * 4, (BYTE*)map.pData + (size_t)y * map.RowPitch, (size_t)w * 4);
                ctx->Unmap(staging, 0);
                staging->Release();
                tex->Release();
                res->Release();
                dup->ReleaseFrame();
                black = AllBlack(cpu, w, h, w * 4);
            }
            double ms = QpcMs(Qpc() - t);
            MonResult& r = g_res[g_resCount++];
            r = { (int)od.DesktopCoordinates.left, (int)od.DesktopCoordinates.top, w, h, ms, black, (int)dd.Rotation, attempts };
            dup->Release();
            out1->Release();
            out->Release();
            // cpu buffer kept until exit on purpose
        }
        adapter->Release();
    }
    factory->Release();
    g_dxgiInitMs = QpcMs(Qpc() - tInit);
}

static void Info()
{
    IDXGIFactory1* factory = nullptr;
    CreateDXGIFactory1(IID_PPV_ARGS(&factory));
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; a++) {
        DXGI_ADAPTER_DESC1 ad;
        adapter->GetDesc1(&ad);
        IDXGIOutput* out = nullptr;
        for (UINT o = 0; adapter->EnumOutputs(o, &out) != DXGI_ERROR_NOT_FOUND; o++) {
            IDXGIOutput6* o6 = nullptr;
            DXGI_OUTPUT_DESC1 d = {};
            if (SUCCEEDED(out->QueryInterface(IID_PPV_ARGS(&o6)))) { o6->GetDesc1(&d); o6->Release(); }
            UINT dx = 0, dy = 0;
            typedef HRESULT(WINAPI * GetDpiFn)(HMONITOR, int, UINT*, UINT*);
            GetDpiFn getDpi = (GetDpiFn)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor");
            if (getDpi) getDpi(d.Monitor, 0, &dx, &dy);
            RECT r = d.DesktopCoordinates;
            wprintf(L"%ls on \"%ls\": rect (%ld,%ld)-(%ld,%ld) %ldx%ld, dpi %u (%u%%), rotation %d, %ls, %u bpc\n",
                d.DeviceName, ad.Description, r.left, r.top, r.right, r.bottom, r.right - r.left, r.bottom - r.top,
                dx, dx * 100 / 96, (int)d.Rotation,
                d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 ? L"HDR on" : L"SDR", d.BitsPerColor);
            out->Release();
        }
        adapter->Release();
    }
    factory->Release();
}

static int Bench(const wchar_t* backend, int runs, const wchar_t* csv)
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (int r = 0; r < runs; r++) {
        wchar_t cmd[1024];
        LONGLONG t0 = Qpc();
        swprintf(cmd, 1024, L"\"%ls\" %ls --t0 %lld --out \"%ls\" --run %d", self, backend, t0, csv, r);
        STARTUPINFOW si = { sizeof(si) };
        PROCESS_INFORMATION pi;
        if (!CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 2;
        CloseHandle(pi.hThread);
        WaitForSingleObject(pi.hProcess, INFINITE);
        CloseHandle(pi.hProcess);
        Sleep(400);
    }
    return 0;
}

static bool ModuleLoaded(const wchar_t* name) { return GetModuleHandleW(name) != nullptr; }

int wmain(int argc, wchar_t** argv)
{
    LONGLONG tMain = Qpc();
    QueryPerformanceFrequency(&g_freq);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (argc < 2) { wprintf(L"usage: see header of spike_capture.cpp\n"); return 1; }
    if (!wcscmp(argv[1], L"info")) { Info(); return 0; }
    if (!wcscmp(argv[1], L"bench") && argc >= 5) return Bench(argv[2], _wtoi(argv[3]), argv[4]);

    const wchar_t* backend = argv[1];
    LONGLONG t0 = 0;
    const wchar_t* csv = nullptr;
    int run = 0;
    for (int i = 2; i + 1 < argc; i++) {
        if (!wcscmp(argv[i], L"--t0")) t0 = _wtoi64(argv[++i]);
        else if (!wcscmp(argv[i], L"--out")) csv = argv[++i];
        else if (!wcscmp(argv[i], L"--run")) run = _wtoi(argv[++i]);
    }

    PROCESS_MEMORY_COUNTERS_EX before = { sizeof(before) };
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&before, sizeof(before));

    LONGLONG tGrab = Qpc();
    if (!wcscmp(backend, L"gdi")) GrabGdi(true);
    else if (!wcscmp(backend, L"gdi-nocb")) GrabGdi(false);
    else if (!wcscmp(backend, L"dxgi")) GrabDxgi();
    else { wprintf(L"unknown backend\n"); return 1; }
    LONGLONG tDone = Qpc();

    PROCESS_MEMORY_COUNTERS_EX after = { sizeof(after) };
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&after, sizeof(after));
    const double MB = 1024.0 * 1024.0;

    double spawnToMain = t0 ? QpcMs(tMain - t0) : -1;
    double spawnToDone = t0 ? QpcMs(tDone - t0) : -1;
    double grabTotal = QpcMs(tDone - tGrab);
    wchar_t line[512];
    swprintf(line, 512, L"RUN,%ls,%d,%.2f,%.2f,%.2f,%.1f,%.1f,%.1f,%.1f,%d,%d\n",
        backend, run, spawnToMain, grabTotal, spawnToDone,
        before.PrivateUsage / MB, after.PrivateUsage / MB, after.PeakPagefileUsage / MB, after.PeakWorkingSetSize / MB,
        ModuleLoaded(L"d3d11.dll") ? 1 : 0, ModuleLoaded(L"dxgi.dll") ? 1 : 0);
    wprintf(L"%ls", line);
    FILE* f = csv ? _wfopen(csv, L"a") : nullptr;
    if (f) fputws(line, f);
    for (int i = 0; i < g_resCount; i++) {
        MonResult& r = g_res[i];
        swprintf(line, 512, L"MON,%ls,%d,%d,%d,%d,%d,%d,%.2f,%d,%d,%d\n",
            backend, run, i, r.x, r.y, r.w, r.h, r.grabMs, r.black ? 1 : 0, r.rotation, r.attempts);
        wprintf(L"%ls", line);
        if (f) fputws(line, f);
    }
    if (f) fclose(f);
    return 0;
}
