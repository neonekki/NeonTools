// Spike: can PicoShot own Win+Shift+S through RegisterHotKey?
//
// Prints the DisabledHotkeys value and Explorer's start time, then tries to register
// Win+Shift+S and Win+S (to see what the registry value also takes away from Windows).
//
//   spike_hotkey                 register, report, unregister, exit
//   spike_hotkey --inject        also send a synthetic Win+Shift+S and report who handled it
//   spike_hotkey --hold 30       keep the hotkey for 30 s and print every WM_HOTKEY (manual test)
//
// This program never writes the registry. Changing DisabledHotkeys is done by hand or by
// takeover.ps1, so every system change stays visible and reversible.
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <wchar.h>

static double NowMs()
{
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)f.QuadPart;
}

static void PrintDisabledHotkeys()
{
    wchar_t val[256] = L"";
    DWORD size = sizeof(val);
    LSTATUS st = RegGetValueW(HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Advanced",
        L"DisabledHotkeys", RRF_RT_REG_SZ, nullptr, val, &size);
    if (st == ERROR_SUCCESS) wprintf(L"DisabledHotkeys = \"%ls\"\n", val);
    else wprintf(L"DisabledHotkeys = (absent, status %ld)\n", st);
}

// Prints when the shell explorer.exe started, so a run can tell if Explorer was restarted.
static void PrintExplorerStart()
{
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    DWORD pid = 0;
    if (tray) GetWindowThreadProcessId(tray, &pid);
    HANDLE p = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr;
    FILETIME c, e, k, u;
    if (p && GetProcessTimes(p, &c, &e, &k, &u)) {
        SYSTEMTIME st, lt;
        FileTimeToSystemTime(&c, &st);
        SystemTimeToTzSpecificLocalTime(nullptr, &st, &lt);
        wprintf(L"Shell explorer.exe pid %lu started %02d:%02d:%02d\n", pid, lt.wHour, lt.wMinute, lt.wSecond);
    } else {
        wprintf(L"Shell explorer.exe not found\n");
    }
    if (p) CloseHandle(p);
}

static bool TryRegister(int id, UINT mods, UINT vk, const wchar_t* name)
{
    BOOL ok = RegisterHotKey(nullptr, id, mods | MOD_NOREPEAT, vk);
    DWORD err = ok ? 0 : GetLastError();
    wprintf(L"RegisterHotKey(%ls): %ls", name, ok ? L"OK" : L"FAILED");
    if (!ok) wprintf(L" (error %lu%ls)", err, err == ERROR_HOTKEY_ALREADY_REGISTERED ? L", already registered" : L"");
    wprintf(L"\n");
    return ok != FALSE;
}

struct ProcList { DWORD pid[1024]; int n; };

static void SnapshotProcs(ProcList* out)
{
    out->n = 0;
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe = { sizeof(pe) };
    for (BOOL more = Process32FirstW(s, &pe); more && out->n < 1024; more = Process32NextW(s, &pe))
        out->pid[out->n++] = pe.th32ProcessID;
    CloseHandle(s);
}

static void PrintNewProcs(const ProcList* before)
{
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W pe = { sizeof(pe) };
    int found = 0;
    for (BOOL more = Process32FirstW(s, &pe); more; more = Process32NextW(s, &pe)) {
        bool old = false;
        for (int i = 0; i < before->n; i++) if (before->pid[i] == pe.th32ProcessID) { old = true; break; }
        if (!old) { wprintf(L"  new process: %ls (pid %lu)\n", pe.szExeFile, pe.th32ProcessID); found++; }
    }
    if (!found) wprintf(L"  no new processes\n");
    CloseHandle(s);
}

static void ProcessNameOf(HWND h, wchar_t* out, DWORD cch)
{
    out[0] = 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return;
    wchar_t full[MAX_PATH];
    DWORD n = MAX_PATH;
    if (QueryFullProcessImageNameW(p, 0, full, &n)) {
        const wchar_t* base = wcsrchr(full, L'\\');
        lstrcpynW(out, base ? base + 1 : full, (int)cch);
    }
    CloseHandle(p);
}

static void Key(INPUT* in, WORD vk, bool up)
{
    ZeroMemory(in, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in->ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
}

static void InjectWinShiftS()
{
    INPUT in[6];
    Key(&in[0], VK_LWIN, false);
    Key(&in[1], VK_LSHIFT, false);
    Key(&in[2], 'S', false);
    Key(&in[3], 'S', true);
    Key(&in[4], VK_LSHIFT, true);
    Key(&in[5], VK_LWIN, true);
    UINT sent = SendInput(6, in, sizeof(INPUT));
    wprintf(L"SendInput Win+Shift+S: %u of 6 events sent\n", sent);
}

// Waits up to ms for WM_HOTKEY on this thread. Returns latency in ms, or -1.
static double WaitHotkey(double t0, DWORD ms)
{
    double deadline = t0 + ms;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE))
            if (m.message == WM_HOTKEY && m.wParam == 1) return NowMs() - t0;
        double left = deadline - NowMs();
        if (left <= 0) return -1;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, (DWORD)left, QS_ALLINPUT);
    }
}

int wmain(int argc, wchar_t** argv)
{
    bool inject = false;
    int hold = 0;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--inject")) inject = true;
        else if (!wcscmp(argv[i], L"--hold") && i + 1 < argc) hold = _wtoi(argv[++i]);
    }

    OSVERSIONINFOW v = { sizeof(v) };
#pragma warning(suppress : 4996)
    GetVersionExW(&v);   // Manifest-less exe reports 6.2, so read the build from the registry too.
    wchar_t disp[64] = L"", build[16] = L"";
    DWORD sz = sizeof(disp);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"DisplayVersion", RRF_RT_REG_SZ, nullptr, disp, &sz);
    sz = sizeof(build);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"CurrentBuild", RRF_RT_REG_SZ, nullptr, build, &sz);
    wprintf(L"Windows %ls build %ls\n", disp, build);
    PrintDisabledHotkeys();
    PrintExplorerStart();

    bool own = TryRegister(1, MOD_WIN | MOD_SHIFT, 'S', L"Win+Shift+S");
    bool ownWinS = TryRegister(2, MOD_WIN, 'S', L"Win+S (side effect check)");
    if (ownWinS) UnregisterHotKey(nullptr, 2);   // never keep Win+S

    // Control probes: Win+<letter> and Win+Shift+<letter> for each letter given with --letters.
    // Each registration is released right away.
    for (int i = 1; i + 1 < argc; i++) {
        if (wcscmp(argv[i], L"--letters")) continue;
        for (const wchar_t* c = argv[i + 1]; *c; c++) {
            wchar_t name[32];
            UINT vk = (UINT)towupper(*c);
            swprintf(name, 32, L"Win+%c", (wchar_t)vk);
            if (TryRegister(10, MOD_WIN, vk, name)) UnregisterHotKey(nullptr, 10);
            swprintf(name, 32, L"Win+Shift+%c", (wchar_t)vk);
            if (TryRegister(11, MOD_WIN | MOD_SHIFT, vk, name)) UnregisterHotKey(nullptr, 11);
        }
    }

    if (inject) {
        ProcList before;
        SnapshotProcs(&before);
        HWND fgBefore = GetForegroundWindow();
        double t0 = NowMs();
        InjectWinShiftS();
        double lat = own ? WaitHotkey(t0, 1000) : -1;
        if (own) {
            if (lat >= 0) wprintf(L"WM_HOTKEY received after %.2f ms\n", lat);
            else wprintf(L"WM_HOTKEY NOT received within 1000 ms\n");
        }
        Sleep(1500);   // give the Windows snip overlay time to appear if Windows handled it
        HWND fg = GetForegroundWindow();
        wchar_t cls[128] = L"", proc[MAX_PATH] = L"";
        GetClassNameW(fg, cls, 128);
        ProcessNameOf(fg, proc, MAX_PATH);
        wprintf(L"Foreground after inject: class=\"%ls\" process=%ls (%ls)\n", cls, proc,
                fg == fgBefore ? L"unchanged" : L"changed");
        PrintNewProcs(&before);
        bool snip = !_wcsicmp(proc, L"ScreenClippingHost.exe") || !_wcsicmp(proc, L"SnippingTool.exe");
        if (snip) {
            wprintf(L"Windows snip overlay is up. Sending Esc to close it.\n");
            INPUT esc[2];
            Key(&esc[0], VK_ESCAPE, false);
            Key(&esc[1], VK_ESCAPE, true);
            SendInput(2, esc, sizeof(INPUT));
        }
        wprintf(L"RESULT: %ls\n",
            own && lat >= 0 && !snip ? L"PicoShot owns Win+Shift+S, Windows snip did not open" :
            own && lat >= 0 && snip  ? L"both fired: PicoShot got WM_HOTKEY AND the Windows snip opened" :
            !own && snip             ? L"Windows owns Win+Shift+S (snip opened)" :
                                       L"inconclusive, see lines above");
    }

    if (own && hold > 0) {
        wprintf(L"Holding Win+Shift+S for %d s. Press it now.\n", hold);
        double end = NowMs() + hold * 1000.0;
        int count = 0;
        while (NowMs() < end) {
            double t = NowMs();
            if (WaitHotkey(t, (DWORD)(end - t)) >= 0) wprintf(L"  WM_HOTKEY #%d\n", ++count);
        }
        wprintf(L"Received %d hotkey presses\n", count);
    }

    if (own) UnregisterHotKey(nullptr, 1);
    return own ? 0 : 1;
}
