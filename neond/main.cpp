// Neond.exe: the NeonTools supervisor. It answers NeonSnip's
// control contract (docs/INTEGRATION.md in apps/neonsnip).
//
// One thread, one hidden top-level window, blocked in MsgWaitForMultipleObjects. No polling.
// It owns the one tray icon and the one start-with-Windows entry ("NeonTools", present while any
// app is on), arms NeonSnip's capture hotkey, keeps NeonStart.exe running as its child (started
// again after a crash), and runs TaskbarLite.exe --apply at start and after Explorer restarts.
// Children (NeonStart, captures, TaskbarLite) group under "NeonTools" in Task Manager.
//
// Command line:
//   Neond.exe                     normal start
//   Neond.exe --quit              ask a running Neond to exit, wait up to 5 s
//   Neond.exe --uninstall         quit a running Neond and remove the Run value
//   Neond.exe --settings <path>   use another NeonSnip settings.ini (development and tests)
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "common/settings.h"
#include "apps.h"
#include "appid.h"
#include "hotkey.h"
#include "startup.h"
#include "tray.h"
#include "resource_ids.h"
#include "version.h"
#include <strsafe.h>

struct DaemonState {
    HINSTANCE inst;
    HWND hwnd;
    HANDLE instanceMutex;
    UINT commandMsg;
    UINT taskbarCreatedMsg;
    Settings settings;
    bool settingsWarning;
    bool hotkeyActive;
    int lastError;
    HANDLE capture;      // the newest NeonSnip.exe, watched for a crash; null when none
    HANDLE standby;      // a capture process waiting for goEvent; null when none
    DWORD standbyPid;
    HANDLE goEvent;      // NEONSNIP_STANDBY_EVENT_FMT with this pid
    UINT openStartMsg;   // NEOND_OPEN_START_MESSAGE from NeonHook.dll
    int startCrashes;    // NeonStart crashes in the last minute
    ULONGLONG firstCrash;
    bool applyPending;   // kTaskbarApplyTimer is running
};
static DaemonState g;

static const wchar_t kTitle[] = L"NeonTools";
static const UINT_PTR kStartRetryTimer = 1;
static const UINT_PTR kTaskbarApplyTimer = 2;

// ---- helpers ----

static void Notify(DWORD flags, const wchar_t* fmt, ...)
{
    wchar_t text[1025];   // bounded by StringCchVPrintfW
    va_list a;
    va_start(a, fmt);
    StringCchVPrintfW(text, _countof(text), fmt, a);
    va_end(a);
    if (flags == NIIF_ERROR || flags == NIIF_WARNING) LogError(L"%s", text);
    TrayBalloon(g.hwnd, flags, kTitle, text);
}

static void UpdateTray()
{
    wchar_t tip[128];
    TrayState state;
    if (g.settings.enabled && !g.hotkeyActive) {
        state = TRAY_WARNING;
        StringCchPrintfW(tip, _countof(tip), L"NeonTools: %s unavailable", g.settings.hotkeyText);
    } else {
        state = TRAY_OK;
        StringCchCopyW(tip, _countof(tip), L"NeonTools");
    }
    TraySetState(g.hwnd, state, tip);
}

static void TrimWorkingSet()
{
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
}

// ---- settings ----

// Creates settings.ini from the embedded settings.default.ini if it does not exist.
static bool EnsureSettingsFile()
{
    const wchar_t* path = PathSettingsFile();
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return true;
    DWORD e = GetLastError();
    if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND) return false;
    if (!PathEnsureDir(PathSettingsDir())) return false;

    HRSRC res = FindResourceW(g.inst, MAKEINTRESOURCEW(IDR_DEFAULT_SETTINGS), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(g.inst, res) : nullptr;
    const void* data = mem ? LockResource(mem) : nullptr;
    DWORD size = res ? SizeofResource(g.inst, res) : 0;
    if (!data || !size) return false;

    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_EXISTS;
    DWORD written = 0;
    BOOL ok = WriteFile(f, data, size, &written, nullptr) && written == size;
    CloseHandle(f);
    if (!ok) DeleteFileW(path);
    LogDebug(L"created %s from defaults", path);
    return ok != FALSE;
}

static void EnsureStandby();

static void ArmHotkey()
{
    HotkeyDisarm(g.hwnd);
    g.hotkeyActive = false;
    if (!g.settings.enabled) return;

    const HotkeySpec* hk = &g.settings.hotkey;
    bool snip = IsWindowsSnipHotkey(hk);
    bool takeover = snip && g.settings.takeoverWindowsHandler;
    DWORD err = 0;
    HotkeyArmResult r = HotkeyArm(g.hwnd, hk, takeover, &err);
    if (r == ARM_OK) {
        g.hotkeyActive = true;
        LogDebug(L"hotkey %s armed (%s)", g.settings.hotkeyText, takeover ? L"keyboard hook" : L"RegisterHotKey");
    } else if (r == ARM_HOOK_FAILED) {
        g.lastError = NEONSNIP_ERR_HOOK_FAILED;
        Notify(NIIF_ERROR, L"Could not take over %s (error %lu). Choose Restart in the tray menu to try again.",
               g.settings.hotkeyText, err);
    } else {
        g.lastError = NEONSNIP_ERR_HOTKEY_TAKEN;
        if (snip)
            Notify(NIIF_WARNING, L"Windows uses Win+Shift+S. Set takeover_windows_handler=true or pick another hotkey in settings.ini.");
        else
            Notify(NIIF_WARNING, L"%s is already used by another program (error %lu). Close it, or pick another hotkey in settings.ini.",
                   g.settings.hotkeyText, err);
    }
}

static void ApplyStartup();

// Reads settings.ini and applies everything. lastError ends as the most recent problem.
static void LoadAndApply()
{
    g.lastError = NEONSNIP_ERR_NONE;
    g.settingsWarning = false;
    SettingsDefaults(&g.settings);

    if (!EnsureSettingsFile()) {
        g.lastError = NEONSNIP_ERR_SETTINGS_WRITE;
        g.settingsWarning = true;
        Notify(NIIF_WARNING, L"Could not create %s. NeonSnip uses default settings.", PathSettingsFile());
    }

    IniDoc doc;
    IniInit(&doc);
    IniLoadResult lr = IniLoadFile(&doc, PathSettingsFile());
    if (lr == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&g.settings, &doc, &rep);
        LogSetLevel(g.settings.logLevel);
        if (rep.invalidCount) {
            g.lastError = NEONSNIP_ERR_SETTINGS_INVALID;
            g.settingsWarning = true;
            Notify(NIIF_WARNING, L"settings.ini has %d invalid value(s), defaults are used for them. First: %s",
                   rep.invalidCount, rep.firstInvalid);
        }
        if (g.settings.schemaVersion > NEONSNIP_SCHEMA_VERSION) {
            g.lastError = NEONSNIP_ERR_SETTINGS_NEWER;
            g.settingsWarning = true;
            Notify(NIIF_WARNING, L"settings.ini is from a newer NeonSnip (schema %d). Update NeonSnip; unknown settings are ignored.",
                   g.settings.schemaVersion);
        }
    } else if (lr != INI_MISSING) {
        g.lastError = NEONSNIP_ERR_SETTINGS_UNREADABLE;
        g.settingsWarning = true;
        Notify(NIIF_WARNING, L"settings.ini could not be read%s. NeonSnip uses default settings.",
               lr == INI_BAD_ENCODING ? L" (not UTF-8)" : L"");
    }
    IniFree(&doc);
    if (!AppsInstalled(L"NeonSnip")) g.settings.enabled = false;   // left out in setup; settings.ini keeps its value
    LogSetLevel(g.settings.logLevel);
    LogDebug(L"settings loaded from %s", PathSettingsFile());

    ApplyStartup();
    ArmHotkey();
    EnsureStandby();
    UpdateTray();
}

// The one Run value exists while any app is on. NeonSnip's start_with_windows is not used here.
static void ApplyStartup()
{
    if (!StartupApply(g.settings.enabled || AppsStartEnabled() || AppsTaskbarEnabled())) {
        g.lastError = NEONSNIP_ERR_STARTUP_KEY;
        Notify(NIIF_WARNING, L"Could not update the start-with-Windows entry.");
    }
}

// Writes [general] enabled to settings.ini, keeping every other line, then applies it.
static void SetEnabled(bool on)
{
    g.settings.enabled = on;
    IniDoc doc;
    IniInit(&doc);
    IniLoadResult lr = IniLoadFile(&doc, PathSettingsFile());
    bool saved = (lr == INI_OK || lr == INI_MISSING) && PathEnsureDir(PathSettingsDir())
              && IniSet(&doc, L"general", L"enabled", on ? L"true" : L"false")
              && IniSaveFile(&doc, PathSettingsFile());
    IniFree(&doc);
    if (!saved) {
        g.lastError = NEONSNIP_ERR_SETTINGS_WRITE;
        Notify(NIIF_WARNING, L"Could not save enabled=%s to settings.ini. The change lasts until NeonSnip restarts.",
               on ? L"true" : L"false");
    }
    ApplyStartup();
    ArmHotkey();
    EnsureStandby();
    UpdateTray();
}

static LRESULT Status()
{
    LRESULT flags = NEONSNIP_STATUS_RUNNING;
    if (g.settings.enabled) flags |= NEONSNIP_STATUS_ENABLED;
    if (g.hotkeyActive) flags |= NEONSNIP_STATUS_HOTKEY_ACTIVE;
    if (HotkeyIsHooked()) flags |= NEONSNIP_STATUS_TAKEOVER_ACTIVE;
    if (g.settingsWarning) flags |= NEONSNIP_STATUS_SETTINGS_WARNING;
    if (StartupIsRegistered()) flags |= NEONSNIP_STATUS_STARTUP_REGISTERED;
    if (AppsStartEnabled()) flags |= NEOND_STATUS_START_ENABLED;
    if (AppsStartProcess()) flags |= NEOND_STATUS_START_RUNNING;
    if (AppsTaskbarEnabled()) flags |= NEOND_STATUS_TASKBAR_ENABLED;
    return flags | ((LRESULT)(g.lastError & 0xFFFF) << 16);
}

// ---- capture spawn ----

// Starts NeonSnip\NeonTools.exe with args (plus --settings when overridden). Null on failure.
static HANDLE SpawnCapture(const wchar_t* args, DWORD* pid)
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 3];
    StringCchPrintfW(exe, _countof(exe), L"%s\\NeonSnip\\NeonTools.exe", PathExeDir());
    StringCchPrintfW(cmd, _countof(cmd), L"\"%s\" %s", exe, args);
    if (PathSettingsOverridden()) {
        StringCchCatW(cmd, _countof(cmd), L" --settings \"");
        StringCchCatW(cmd, _countof(cmd), PathSettingsFile());
        StringCchCatW(cmd, _countof(cmd), L"\"");
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        DWORD err = GetLastError();
        g.lastError = NEONSNIP_ERR_SPAWN_FAILED;
        Notify(NIIF_ERROR, L"Could not start NeonSnip (error %lu). Reinstall NeonSnip.", err);
        return nullptr;
    }
    CloseHandle(pi.hThread);
    *pid = pi.dwProcessId;
    return pi.hProcess;
}

// While NeonSnip is on, one capture process waits for the hotkey (WaitForGo in the capture's main.cpp), so
// Task Manager has long grouped it under NeonTools when a capture starts. It idles at well under 1 MB.
static void EnsureStandby()
{
    if (g.standby && (!g.settings.enabled || WaitForSingleObject(g.standby, 0) != WAIT_TIMEOUT)) {
        if (!g.settings.enabled) TerminateProcess(g.standby, 0);   // it holds nothing yet
        CloseHandle(g.standby);
        g.standby = nullptr;
    }
    if (!g.settings.enabled || g.standby) return;
    if (!g.goEvent) {
        wchar_t name[64];
        StringCchPrintfW(name, _countof(name), NEONSNIP_STANDBY_EVENT_FMT, GetCurrentProcessId());
        if (!(g.goEvent = CreateEventW(nullptr, FALSE, FALSE, name))) return;
    }
    wchar_t args[32];
    StringCchPrintfW(args, _countof(args), L"--standby %lu", GetCurrentProcessId());
    g.standby = SpawnCapture(args, &g.standbyPid);
}

static void Trigger()
{
    if (!g.settings.enabled) return;
    // A capture is already open: ignore the press (the capture process also checks).
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, NEONSNIP_CAPTURE_MUTEX);
    if (m) {
        CloseHandle(m);
        LogDebug(L"hotkey pressed while a capture is open, ignored");
        return;
    }
    HANDLE process;
    DWORD pid;
    if (g.standby && WaitForSingleObject(g.standby, 0) == WAIT_TIMEOUT && SetEvent(g.goEvent)) {
        process = g.standby, pid = g.standbyPid;
        g.standby = nullptr;   // the next one starts once this capture ends, not while it grabs the screen
    } else {
        LARGE_INTEGER t0;
        QueryPerformanceCounter(&t0);
        wchar_t args[64];
        StringCchPrintfW(args, _countof(args), L"--capture --t0 %I64d", t0.QuadPart);
        if (!(process = SpawnCapture(args, &pid))) return;
    }
    AllowSetForegroundWindow(pid);
    if (g.capture) CloseHandle(g.capture);   // an earlier one still showing its toast is no longer watched
    g.capture = process;
    LogDebug(L"capture started, pid %lu", pid);
}

// NeonSnip.exe ended. It reports its own failures (exit code 1); a crash cannot, so the
// daemon does: NTSTATUS error codes such as 0xC0000005. Killed processes (0xFFFFFFFF) are not crashes.
static void CaptureExited()
{
    DWORD code = 0;
    GetExitCodeProcess(g.capture, &code);
    CloseHandle(g.capture);
    g.capture = nullptr;
    EnsureStandby();
    if (code >= 0xC0000000u && code <= 0xCFFFFFFFu) {
        g.lastError = NEONSNIP_ERR_CAPTURE_CRASHED;
        Notify(NIIF_ERROR, L"NeonSnip closed unexpectedly (error 0x%08lX). The screenshot was not copied or saved.",
               (unsigned long)code);
    } else {
        LogDebug(L"capture exited, code %lu", (unsigned long)code);
    }
}

// ---- tray menu actions ----

static bool StartSelf()
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 3];
    StringCchPrintfW(exe, _countof(exe), L"%s\\NeonTools.exe", PathExeDir());
    StringCchPrintfW(cmd, _countof(cmd), L"\"%s\"", exe);
    if (PathSettingsOverridden()) {
        StringCchCatW(cmd, _countof(cmd), L" --settings \"");
        StringCchCatW(cmd, _countof(cmd), PathSettingsFile());
        StringCchCatW(cmd, _countof(cmd), L"\"");
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Restart = release everything, start a fresh daemon, exit.
// Closes NeonStart and waits for it, so the next Neond starts a fresh one as its own child.
static void CloseStart()
{
    HANDLE p = AppsStartProcess();
    HWND menu = FindWindowW(L"NeonStart.Menu", nullptr);
    if (menu) PostMessageW(menu, WM_CLOSE, 0, 0);
    if (p && menu) WaitForSingleObject(p, 3000);
}

static void Restart()
{
    HotkeyDisarm(g.hwnd);   // before the wait: a blocked keyboard hook delays every key in the session
    CloseStart();
    TrayRemove(g.hwnd);
    CloseHandle(g.instanceMutex);   // the new instance must be able to take it
    g.instanceMutex = nullptr;
    if (StartSelf()) {
        DestroyWindow(g.hwnd);
        return;
    }
    DWORD err = GetLastError();
    g.instanceMutex = CreateMutexW(nullptr, FALSE, NEONSNIP_DAEMON_MUTEX);
    TrayAdd(g.hwnd);
    ArmHotkey();
    EnsureStandby();
    UpdateTray();
    Notify(NIIF_ERROR, L"Restart failed (error %lu). NeonTools keeps running.", err);
    if (AppsStartEnabled()) AppsStartLaunch(L"");
}

static bool HubPresent()
{
    wchar_t exe[MAX_PATH];
    StringCchPrintfW(exe, _countof(exe), L"%s\\Hub\\NeonTools.exe", PathExeDir());
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
}

// Brings an open Hub forward. Starting a second one would load all of WinUI only to do the same.
static bool FocusHub()
{
    HWND w = FindWindowW(L"WinUIDesktopWin32WindowClass", L"NeonTools Hub");
    if (!w) return false;
    DWORD pid = 0, n = MAX_PATH;
    GetWindowThreadProcessId(w, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wchar_t exe[MAX_PATH];
    const bool known = QueryFullProcessImageNameW(p, 0, exe, &n) != FALSE;
    CloseHandle(p);
    const wchar_t* name = known ? wcsrchr(exe, L'\\') : nullptr;
    if (!name || lstrcmpiW(name + 1, L"NeonTools.exe")) return false;
    if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
    return SetForegroundWindow(w) != FALSE;
}

// page: null for Home, or an app id (neonstart, neonsnip, neonbar)
static void OpenHub(const wchar_t* page = nullptr)
{
    if (!page && FocusHub()) return;
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 40];
    StringCchPrintfW(exe, _countof(exe), L"%s\\Hub\\NeonTools.exe", PathExeDir());
    StringCchPrintfW(cmd, _countof(cmd), page ? L"\"%s\" --page %s" : L"\"%s\"", exe, page);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        Notify(NIIF_WARNING, L"Could not start NeonTools Hub (error %lu).", GetLastError());
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// NeonStart turns the stock Start menu off and on itself (it asks for admin), so Neond only
// starts it with -enable, or tells it to turn off and exit.
static void SetStart(bool on)
{
    if (on) {
        if (!AppsStartLaunch(L"-enable")) Notify(NIIF_ERROR, L"Could not start NeonStart.");
    } else if (!AppsStartCommand(1) && !AppsStartLaunch(L"-disable")) {
        Notify(NIIF_ERROR, L"Could not start NeonStart to turn it off.");
    }
}

static void SetTaskbar(bool on)
{
    if (!AppsSetTaskbarEnabled(on)) {
        Notify(NIIF_WARNING, L"Could not save the NeonBar setting.");
        return;
    }
    if (on) AppsTaskbarRun(L"--apply");
    else Notify(NIIF_INFO, L"NeonBar is off. The taskbar keeps its look until Explorer restarts or you sign out.");
    ApplyStartup();
}

// The tray menu stays short: every setting and on/off switch lives in the Hub.
static void OnTrayMenu()
{
    HMENU m = CreatePopupMenu();
    if (!m) return;
    AppendMenuW(m, MF_STRING | (HubPresent() ? 0 : MF_GRAYED), IDM_HUB, L"Open NeonTools &Hub");
    AppendMenuW(m, MF_STRING | (g.settings.enabled ? 0 : MF_GRAYED), IDM_CAPTURE, L"Take s&creenshot");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, IDM_RESTART, L"&Restart");
    AppendMenuW(m, MF_STRING, IDM_QUIT, L"E&xit");
    switch (TrayShowMenu(g.hwnd, m, g.settings.theme)) {
    case IDM_HUB: OpenHub(); break;
    case IDM_CAPTURE: Trigger(); break;
    case IDM_RESTART: Restart(); return;
    case IDM_QUIT: HotkeyDisarm(g.hwnd); CloseStart(); DestroyWindow(g.hwnd); return;
    }
    TrimWorkingSet();   // the menu pulls in some pages; give them back
}

// NeonStart crashed: start it again after 1, 2, then 3 seconds; after 3 crashes in a minute, stop.
static void StartCrashed()
{
    const ULONGLONG now = GetTickCount64();
    if (now - g.firstCrash > 60000) g.startCrashes = 0, g.firstCrash = now;
    if (++g.startCrashes > 3) {
        Notify(NIIF_ERROR, L"NeonStart keeps closing unexpectedly, so it was not started again. Choose Restart to try again.");
        return;
    }
    SetTimer(g.hwnd, kStartRetryTimer, 1000u * g.startCrashes, nullptr);
}

// ---- commands from Toolkit ----

static LRESULT HandleCommand(WPARAM cmd)
{
    LogDebug(L"command %u", (unsigned)cmd);
    switch (cmd) {
    case NEONSNIP_CMD_RELOAD: LoadAndApply(); return 1;
    case NEONSNIP_CMD_ENABLE: SetEnabled(true); return 1;
    case NEONSNIP_CMD_DISABLE: SetEnabled(false); return 1;
    case NEONSNIP_CMD_GET_STATUS: return Status();
    case NEONSNIP_CMD_QUIT: PostMessageW(g.hwnd, WM_CLOSE, 0, 0); return 1;
    case NEOND_CMD_START_ON: if (!AppsStartEnabled()) SetStart(true); return 1;
    case NEOND_CMD_START_OFF: if (AppsStartEnabled()) SetStart(false); return 1;
    case NEOND_CMD_START_SETTINGS: return AppsStartCommand(2) ? 1 : 0;
    case NEOND_CMD_TASKBAR_ON: SetTaskbar(true); return 1;
    case NEOND_CMD_TASKBAR_OFF: SetTaskbar(false); return 1;
    case NEOND_CMD_TASKBAR_APPLY:   // a held spin button in the Hub sends many: one run per 150 ms
        if (!g.applyPending) g.applyPending = SetTimer(g.hwnd, kTaskbarApplyTimer, 150, nullptr) != 0;
        return 1;
    case NEONSNIP_CMD_GET_VERSION:
        return (NEONSNIP_VERSION_MAJOR << 16) | (NEONSNIP_VERSION_MINOR << 8) | NEONSNIP_VERSION_PATCH;
    case NEONSNIP_CMD_INTERNAL_ALREADY_RUNNING:
        Notify(NIIF_INFO, L"NeonTools is already running. Press %s to take a screenshot.", g.settings.hotkeyText);
        return 1;
    default: return 0;   // includes the reserved CAPTURE
    }
}

// Error text from NeonSnip.exe. The payload is copied and terminated before use.
static LRESULT OnNotify(const COPYDATASTRUCT* cd)
{
    if (!cd->lpData || cd->cbData != sizeof(NeonSnipNotify)) return 0;
    NeonSnipNotify n;
    CopyMemory(&n, cd->lpData, sizeof(n));
    n.text[255] = 0;
    DWORD flags = n.level == NEONSNIP_NOTIFY_ERROR ? NIIF_ERROR
                : n.level == NEONSNIP_NOTIFY_WARNING ? NIIF_WARNING : NIIF_INFO;
    Notify(flags, L"%s", n.text);
    return 1;
}

// ---- window ----

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == g.commandMsg && msg) return HandleCommand(wp);
    if (msg == g.taskbarCreatedMsg && msg) {   // Explorer restarted: the icon and the taskbar's look are gone
        TrayAdd(hwnd);
        UpdateTray();
        if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");   // NeonStart hooks the new explorer itself
        LogDebug(L"TaskbarCreated: tray icon added again");
        return 0;
    }
    if (msg == g.openStartMsg && msg) {   // the Win key found no NeonStart menu
        if (AppsStartEnabled()) AppsStartLaunch(L"-hooked -show");
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == kStartRetryTimer) {
            KillTimer(hwnd, kStartRetryTimer);
            if (AppsStartEnabled()) AppsStartLaunch(L"");
        } else if (wp == kTaskbarApplyTimer) {
            KillTimer(hwnd, kTaskbarApplyTimer);
            g.applyPending = false;
            if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");
        }
        return 0;
    case WM_HOTKEY:
        if (wp == NEONSNIP_HOTKEY_ID) Trigger();
        return 0;
    case WM_NEONSNIP_TRIGGER:
        Trigger();
        return 0;
    case WM_NEONSNIP_TRAY:
        if (LOWORD(lp) == WM_LBUTTONUP) OpenHub();   // left click: the Hub; right click: the short menu
        else if (LOWORD(lp) == WM_RBUTTONUP) OnTrayMenu();
        return 0;
    case WM_COPYDATA: {
        const COPYDATASTRUCT* cd = (const COPYDATASTRUCT*)lp;
        if (cd->dwData == NEONSNIP_CMD_INTERNAL_NOTIFY) return OnNotify(cd);
        return HandleCommand((WPARAM)cd->dwData);
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        HotkeyDisarm(hwnd);
        TrayRemove(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

// --quit: ask a running daemon to exit and wait for it.
static int QuitRunning()
{
    HWND hwnd = FindWindowW(NEONSNIP_DAEMON_WINDOW_CLASS, nullptr);
    if (!hwnd) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    DWORD_PTR result = 0;
    SendMessageTimeoutW(hwnd, RegisterWindowMessageW(NEONSNIP_COMMAND_MESSAGE), NEONSNIP_CMD_QUIT, 0,
                        SMTO_ABORTIFHUNG, 5000, &result);
    DWORD wait = p ? WaitForSingleObject(p, 5000) : WAIT_OBJECT_0;
    if (p) CloseHandle(p);
    return wait == WAIT_OBJECT_0 ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
    NeonSetAppId();
    g.inst = inst;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* settingsOverride = nullptr;
    bool quit = false, uninstall = false;
    for (int i = 1; argv && i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--quit")) quit = true;
        else if (!lstrcmpiW(argv[i], L"--uninstall")) uninstall = true;
        else if (!lstrcmpiW(argv[i], L"--settings") && i + 1 < argc) settingsOverride = argv[++i];
    }

    if (!PathsInit(settingsOverride)) {
        MessageBoxW(nullptr, L"NeonTools could not find its settings folder (%APPDATA%).", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (argv) LocalFree(argv);
    if (quit) return QuitRunning();
    if (uninstall) {
        // Settings and screenshots stay; the uninstaller asks about user data itself.
        int r = QuitRunning();
        return StartupApply(false) ? r : 1;
    }
    g.instanceMutex = CreateMutexW(nullptr, FALSE, NEONSNIP_DAEMON_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(NEONSNIP_DAEMON_WINDOW_CLASS, nullptr);
        DWORD_PTR r;
        if (other)
            SendMessageTimeoutW(other, RegisterWindowMessageW(NEONSNIP_COMMAND_MESSAGE),
                                NEONSNIP_CMD_INTERNAL_ALREADY_RUNNING, 0, SMTO_ABORTIFHUNG, 2000, &r);
        return 0;
    }

    g.commandMsg = RegisterWindowMessageW(NEONSNIP_COMMAND_MESSAGE);
    g.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    g.openStartMsg = RegisterWindowMessageW(NEOND_OPEN_START_MESSAGE);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = NEONSNIP_DAEMON_WINDOW_CLASS;
    // Hidden top-level window, not HWND_MESSAGE: message-only windows miss the
    // TaskbarCreated broadcast, and FindWindow does not see them.
    if (!RegisterClassW(&wc) ||
        !(g.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, NEONSNIP_DAEMON_WINDOW_CLASS, kTitle, WS_POPUP,
                                   0, 0, 0, 0, nullptr, nullptr, inst, nullptr))) {
        MessageBoxW(nullptr, L"NeonTools could not start (window creation failed).", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    TrayAdd(g.hwnd);
    // First run for this user: the apps chosen in setup start out on (AppsSeedDefaults, defaults.ini).
    const bool firstShot = GetFileAttributesW(PathSettingsFile()) == INVALID_FILE_ATTRIBUTES;
    AppsSeedDefaults();
    LoadAndApply();
    bool shotDefault;
    if (firstShot && AppsDefault(L"neonsnip", &shotDefault) && !shotDefault && g.settings.enabled) SetEnabled(false);
    if (AppsStartEnabled() && !AppsStartLaunch(L"")) Notify(NIIF_ERROR, L"Could not start NeonStart.");
    if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");
    TrimWorkingSet();

    // Messages, plus NeonStart and the capture process while they run. Idle, this blocks with no CPU.
    MSG m;
    bool done = false;
    while (!done) {
        HANDLE wait[2];
        DWORD n = 0;
        const HANDLE start = AppsStartProcess();
        if (start) wait[n++] = start;
        if (g.capture) wait[n++] = g.capture;
        DWORD r = MsgWaitForMultipleObjectsEx(n, wait, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r < WAIT_OBJECT_0 + n) {
            if (wait[r - WAIT_OBJECT_0] == start) {
                if (AppsStartExited() && AppsStartEnabled()) StartCrashed();
            } else {
                CaptureExited();
            }
            continue;
        }
        while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
            if (m.message == WM_QUIT) {
                done = true;
                break;
            }
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }
    if (g.capture) CloseHandle(g.capture);
    if (g.instanceMutex) CloseHandle(g.instanceMutex);
    return 0;
}
