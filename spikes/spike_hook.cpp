// Spike: Plan B. A WH_KEYBOARD_LL hook on the main thread swallows Win+Shift+S.
//
//   spike_hook --inject           install hook, send a synthetic Win+Shift+S, report
//   spike_hook --inject --nodummy same, without the dummy key that stops the Start menu
//   spike_hook --hold 30          keep the hook for 30 s, print every catch (press real keys)
//
// The hook only reads key events. It swallows the S down/up of the combo, and before the
// Win key goes up it injects an unassigned key (VK 0xE8) so Windows does not treat the
// Win release as a lone Win tap that opens Start. No thread, no timer: the hook runs on
// this thread's message loop.
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <wchar.h>

static const ULONG_PTR TAG = 0x53594E53;   // "SYNS", marks our own injected events
static const WORD VK_DUMMY = 0xE8;          // unassigned virtual key
static HHOOK g_hook;
static DWORD g_thread;
static bool g_win, g_shift, g_ctrl, g_alt, g_swallowS, g_comboUsed, g_useDummy = true;
static LARGE_INTEGER g_freq;
static double g_cbMax, g_cbSum;
static long g_cbCount, g_catches;

static double NowMs()
{
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)g_freq.QuadPart;
}

static void SendDummy()
{
    INPUT in[2] = {};
    for (int i = 0; i < 2; i++) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = VK_DUMMY;
        in[i].ki.dwFlags = i ? KEYEVENTF_KEYUP : 0;
        in[i].ki.dwExtraInfo = TAG;
    }
    SendInput(2, in, sizeof(INPUT));
}

static LRESULT CALLBACK HookProc(int code, WPARAM wp, LPARAM lp)
{
    double t0 = NowMs();
    LRESULT result = 0;
    bool swallow = false;
    if (code == HC_ACTION) {
        const KBDLLHOOKSTRUCT* k = (const KBDLLHOOKSTRUCT*)lp;
        bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
        if (k->dwExtraInfo != TAG) {
            switch (k->vkCode) {
            case VK_LWIN: case VK_RWIN:
                if (!down && g_comboUsed) {
                    if (g_useDummy) SendDummy();
                    g_comboUsed = false;
                }
                g_win = down;
                break;
            case VK_LSHIFT: case VK_RSHIFT: case VK_SHIFT: g_shift = down; break;
            case VK_LCONTROL: case VK_RCONTROL: case VK_CONTROL: g_ctrl = down; break;
            case VK_LMENU: case VK_RMENU: case VK_MENU: g_alt = down; break;
            case 'S':
                if (down && g_win && g_shift && !g_ctrl && !g_alt) {
                    if (!g_swallowS) {   // ignore auto-repeat
                        g_catches++;
                        PostThreadMessageW(g_thread, WM_APP, 0, 0);
                    }
                    g_swallowS = true;
                    g_comboUsed = true;
                    swallow = true;
                } else if (!down && g_swallowS) {
                    g_swallowS = false;
                    swallow = true;
                }
                break;
            }
        }
    }
    result = swallow ? 1 : CallNextHookEx(g_hook, code, wp, lp);
    double dt = NowMs() - t0;
    g_cbSum += dt;
    g_cbCount++;
    if (dt > g_cbMax) g_cbMax = dt;
    return result;
}

static void Key(INPUT* in, WORD vk, bool up)
{
    ZeroMemory(in, sizeof(*in));
    in->type = INPUT_KEYBOARD;
    in->ki.wVk = vk;
    in->ki.wScan = (WORD)MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    in->ki.dwFlags = (up ? KEYEVENTF_KEYUP : 0) | (vk == VK_LWIN ? KEYEVENTF_EXTENDEDKEY : 0);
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

// Pumps messages for ms. Returns the latency of the first WM_APP (catch), or -1.
static double Pump(double t0, DWORD ms)
{
    double first = -1, end = t0 + ms;
    for (;;) {
        MSG m;
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_APP) {
                if (first < 0) first = NowMs() - t0;
                wprintf(L"  caught Win+Shift+S #%ld\n", g_catches);
            }
            DispatchMessageW(&m);
        }
        double left = end - NowMs();
        if (left <= 0) return first;
        MsgWaitForMultipleObjects(0, nullptr, FALSE, (DWORD)left, QS_ALLINPUT);
    }
}

int wmain(int argc, wchar_t** argv)
{
    QueryPerformanceFrequency(&g_freq);
    bool inject = false;
    int hold = 0;
    for (int i = 1; i < argc; i++) {
        if (!wcscmp(argv[i], L"--inject")) inject = true;
        else if (!wcscmp(argv[i], L"--nodummy")) g_useDummy = false;
        else if (!wcscmp(argv[i], L"--hold") && i + 1 < argc) hold = _wtoi(argv[++i]);
    }
    g_thread = GetCurrentThreadId();
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, HookProc, GetModuleHandleW(nullptr), 0);
    if (!g_hook) { wprintf(L"SetWindowsHookExW failed, error %lu\n", GetLastError()); return 1; }
    wprintf(L"Hook installed. Dummy key before Win up: %ls\n", g_useDummy ? L"on" : L"off");

    if (inject) {
        HWND fgBefore = GetForegroundWindow();
        INPUT in[6];
        Key(&in[0], VK_LWIN, false);
        Key(&in[1], VK_LSHIFT, false);
        Key(&in[2], 'S', false);
        Key(&in[3], 'S', true);
        Key(&in[4], VK_LSHIFT, true);
        Key(&in[5], VK_LWIN, true);
        double t0 = NowMs();
        SendInput(6, in, sizeof(INPUT));
        double lat = Pump(t0, 1500);
        HWND fg = GetForegroundWindow();
        wchar_t cls[128] = L"", proc[MAX_PATH] = L"";
        GetClassNameW(fg, cls, 128);
        ProcessNameOf(fg, proc, MAX_PATH);
        bool start = !_wcsicmp(proc, L"StartMenuExperienceHost.exe") || !_wcsicmp(proc, L"SearchHost.exe");
        wprintf(L"Catch latency: %.2f ms\n", lat);
        wprintf(L"Foreground after: class=\"%ls\" process=%ls (%ls)\n", cls, proc, fg == fgBefore ? L"unchanged" : L"changed");
        if (start) {
            wprintf(L"Start or Search opened. Sending Esc.\n");
            INPUT esc[2];
            Key(&esc[0], VK_ESCAPE, false);
            Key(&esc[1], VK_ESCAPE, true);
            SendInput(2, esc, sizeof(INPUT));
        }
        wprintf(L"RESULT: %ls\n", lat >= 0 && !start ? L"hook caught Win+Shift+S, nothing else opened"
                               : lat >= 0 ? L"hook caught it, but Start or Search opened"
                                          : L"hook did not catch it");
    }
    if (hold > 0) {
        wprintf(L"Holding for %d s. Press Win+Shift+S, then type normally to check nothing else breaks.\n", hold);
        Pump(NowMs(), (DWORD)hold * 1000);
    }
    UnhookWindowsHookEx(g_hook);
    wprintf(L"Hook callbacks: %ld, average %.4f ms, max %.4f ms\n", g_cbCount,
            g_cbCount ? g_cbSum / g_cbCount : 0.0, g_cbMax);
    return 0;
}
