// Picod.exe: the Pico supervisor. It grew out of PicoShotd.exe and still answers PicoShot's
// control contract (docs/INTEGRATION.md in apps/picoshot).
//
// One thread, one hidden top-level window, blocked in MsgWaitForMultipleObjects. No polling.
// It owns the one tray icon and the one start-with-Windows entry ("Pico", present while any
// app is on), arms PicoShot's capture hotkey, keeps PicoStart.exe running as its child (started
// again after a crash), and runs TaskbarLite.exe --apply at start and after Explorer restarts.
// Children (PicoStart, captures, TaskbarLite) group under "Pico" in Task Manager.
//
// Command line:
//   Picod.exe                     normal start
//   Picod.exe --quit              ask a running Picod to exit, wait up to 5 s
//   Picod.exe --uninstall         quit a running Picod and remove the Run value
//   Picod.exe --settings <path>   use another PicoShot settings.ini (development and tests)
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "common/settings.h"
#include "apps.h"
#include "hotkey.h"
#include "settings_menu.h"
#include "startup.h"
#include "tray.h"
#include "resource_ids.h"
#include "version.h"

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
    HANDLE capture;      // the newest PicoShot.exe, watched for a crash; null when none
    UINT openStartMsg;   // PICOD_OPEN_START_MESSAGE from PicoHook.dll
    int startCrashes;    // PicoStart crashes in the last minute
    ULONGLONG firstCrash;
};
static DaemonState g;

static const wchar_t kTitle[] = L"Pico";
static const UINT_PTR kStartRetryTimer = 1;

// ---- helpers ----

static void Notify(DWORD flags, const wchar_t* fmt, ...)
{
    wchar_t text[1025];   // wvsprintfW writes at most 1024 characters
    va_list a;
    va_start(a, fmt);
    wvsprintfW(text, fmt, a);
    va_end(a);
    if (flags == NIIF_ERROR || flags == NIIF_WARNING) LogError(L"%s", text);
    TrayBalloon(g.hwnd, flags, kTitle, text);
}

static void UpdateTray()
{
    wchar_t tip[128];
    TrayState state;
    if (!g.settings.enabled) {
        state = TRAY_OK;
        lstrcpyW(tip, L"Pico");
    } else if (!g.hotkeyActive) {
        state = TRAY_WARNING;
        wsprintfW(tip, L"Pico: %s unavailable", g.settings.hotkeyText);
    } else {
        state = TRAY_OK;
        wsprintfW(tip, L"Pico: %s takes a screenshot", g.settings.hotkeyText);
    }
    TraySetState(g.hwnd, state, tip);
}

static bool LaunchExplorer(const wchar_t* target)
{
    // explorer.exe opens a folder, or a file with its default app. Using it keeps the
    // shell's COM and handler DLLs out of the daemon, so idle memory stays low.
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 2 + 32];
    UINT n = GetWindowsDirectoryW(exe, MAX_PATH);
    if (n == 0 || n > MAX_PATH - 16) return false;
    lstrcatW(exe, L"\\explorer.exe");
    wsprintfW(cmd, L"\"%s\" \"%s\"", exe, target);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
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
        g.lastError = PICOSHOT_ERR_HOOK_FAILED;
        Notify(NIIF_ERROR, L"Could not take over %s (error %lu). Choose Restart in the tray menu to try again.",
               g.settings.hotkeyText, err);
    } else {
        g.lastError = PICOSHOT_ERR_HOTKEY_TAKEN;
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
    g.lastError = PICOSHOT_ERR_NONE;
    g.settingsWarning = false;
    SettingsDefaults(&g.settings);

    if (!EnsureSettingsFile()) {
        g.lastError = PICOSHOT_ERR_SETTINGS_WRITE;
        g.settingsWarning = true;
        Notify(NIIF_WARNING, L"Could not create %s. PicoShot uses default settings.", PathSettingsFile());
    }

    IniDoc doc;
    IniInit(&doc);
    IniLoadResult lr = IniLoadFile(&doc, PathSettingsFile());
    if (lr == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&g.settings, &doc, &rep);
        LogSetLevel(g.settings.logLevel);
        if (rep.invalidCount) {
            g.lastError = PICOSHOT_ERR_SETTINGS_INVALID;
            g.settingsWarning = true;
            Notify(NIIF_WARNING, L"settings.ini has %d invalid value(s), defaults are used for them. First: %s",
                   rep.invalidCount, rep.firstInvalid);
        }
        if (g.settings.schemaVersion > PICOSHOT_SCHEMA_VERSION) {
            g.lastError = PICOSHOT_ERR_SETTINGS_NEWER;
            g.settingsWarning = true;
            Notify(NIIF_WARNING, L"settings.ini is from a newer PicoShot (schema %d). Update PicoShot; unknown settings are ignored.",
                   g.settings.schemaVersion);
        }
    } else if (lr != INI_MISSING) {
        g.lastError = PICOSHOT_ERR_SETTINGS_UNREADABLE;
        g.settingsWarning = true;
        Notify(NIIF_WARNING, L"settings.ini could not be read%s. PicoShot uses default settings.",
               lr == INI_BAD_ENCODING ? L" (not UTF-8)" : L"");
    }
    IniFree(&doc);
    LogSetLevel(g.settings.logLevel);
    LogDebug(L"settings loaded from %s", PathSettingsFile());

    ApplyStartup();
    ArmHotkey();
    UpdateTray();
}

// The one Run value exists while any app is on. PicoShot's start_with_windows is not used here.
static void ApplyStartup()
{
    if (!StartupApply(g.settings.enabled || AppsStartEnabled() || AppsTaskbarEnabled())) {
        g.lastError = PICOSHOT_ERR_STARTUP_KEY;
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
        g.lastError = PICOSHOT_ERR_SETTINGS_WRITE;
        Notify(NIIF_WARNING, L"Could not save enabled=%s to settings.ini. The change lasts until PicoShot restarts.",
               on ? L"true" : L"false");
    }
    ApplyStartup();
    ArmHotkey();
    UpdateTray();
}

static LRESULT Status()
{
    LRESULT flags = PICOSHOT_STATUS_RUNNING;
    if (g.settings.enabled) flags |= PICOSHOT_STATUS_ENABLED;
    if (g.hotkeyActive) flags |= PICOSHOT_STATUS_HOTKEY_ACTIVE;
    if (HotkeyIsHooked()) flags |= PICOSHOT_STATUS_TAKEOVER_ACTIVE;
    if (g.settingsWarning) flags |= PICOSHOT_STATUS_SETTINGS_WARNING;
    if (StartupIsRegistered()) flags |= PICOSHOT_STATUS_STARTUP_REGISTERED;
    if (AppsStartEnabled()) flags |= PICOD_STATUS_START_ENABLED;
    if (AppsStartProcess()) flags |= PICOD_STATUS_START_RUNNING;
    if (AppsTaskbarEnabled()) flags |= PICOD_STATUS_TASKBAR_ENABLED;
    return flags | ((LRESULT)(g.lastError & 0xFFFF) << 16);
}

// ---- capture spawn ----

static void Trigger()
{
    if (!g.settings.enabled) return;
    // A capture is already open: ignore the press (the capture process also checks).
    HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, PICOSHOT_CAPTURE_MUTEX);
    if (m) {
        CloseHandle(m);
        LogDebug(L"hotkey pressed while a capture is open, ignored");
        return;
    }
    LARGE_INTEGER t0;
    QueryPerformanceCounter(&t0);
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 3];
    wsprintfW(exe, L"%s\\PicoShot.exe", PathExeDir());
    wsprintfW(cmd, L"\"%s\" --capture --t0 %I64d", exe, t0.QuadPart);
    if (PathSettingsOverridden()) {
        lstrcatW(cmd, L" --settings \"");
        lstrcatW(cmd, PathSettingsFile());
        lstrcatW(cmd, L"\"");
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        DWORD err = GetLastError();
        g.lastError = PICOSHOT_ERR_SPAWN_FAILED;
        Notify(NIIF_ERROR, L"Could not start PicoShot.exe (error %lu). Reinstall PicoShot.", err);
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    if (g.capture) CloseHandle(g.capture);   // an earlier one still showing its toast is no longer watched
    g.capture = pi.hProcess;
    LogDebug(L"capture started, pid %lu", pi.dwProcessId);
}

// PicoShot.exe ended. It reports its own failures (exit code 1); a crash cannot, so the
// daemon does: NTSTATUS error codes such as 0xC0000005. Killed processes (0xFFFFFFFF) are not crashes.
static void CaptureExited()
{
    DWORD code = 0;
    GetExitCodeProcess(g.capture, &code);
    CloseHandle(g.capture);
    g.capture = nullptr;
    if (code >= 0xC0000000u && code <= 0xCFFFFFFFu) {
        g.lastError = PICOSHOT_ERR_CAPTURE_CRASHED;
        Notify(NIIF_ERROR, L"PicoShot closed unexpectedly (error 0x%08lX). The screenshot was not copied or saved.",
               (unsigned long)code);
    } else {
        LogDebug(L"capture exited, code %lu", (unsigned long)code);
    }
}

// ---- tray menu actions ----

static void OpenSettings()
{
    if (!EnsureSettingsFile() || !LaunchExplorer(PathSettingsFile()))
        Notify(NIIF_WARNING, L"Could not open %s.", PathSettingsFile());
}

static bool StartSelf()
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH * 3];
    wsprintfW(exe, L"%s\\Picod.exe", PathExeDir());
    wsprintfW(cmd, L"\"%s\"", exe);
    if (PathSettingsOverridden()) {
        lstrcatW(cmd, L" --settings \"");
        lstrcatW(cmd, PathSettingsFile());
        lstrcatW(cmd, L"\"");
    }
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

// Restart = release everything, start a fresh daemon, exit.
// Closes PicoStart and waits for it, so the next Picod starts a fresh one as its own child.
static void CloseStart()
{
    HANDLE p = AppsStartProcess();
    HWND menu = FindWindowW(L"PicoStart.Menu", nullptr);
    if (menu) PostMessageW(menu, WM_CLOSE, 0, 0);
    if (p && menu) WaitForSingleObject(p, 3000);
}

static void Restart()
{
    CloseStart();
    HotkeyDisarm(g.hwnd);
    TrayRemove(g.hwnd);
    CloseHandle(g.instanceMutex);   // the new instance must be able to take it
    g.instanceMutex = nullptr;
    if (StartSelf()) {
        DestroyWindow(g.hwnd);
        return;
    }
    DWORD err = GetLastError();
    g.instanceMutex = CreateMutexW(nullptr, FALSE, PICOSHOT_DAEMON_MUTEX);
    TrayAdd(g.hwnd);
    ArmHotkey();
    UpdateTray();
    Notify(NIIF_ERROR, L"Restart failed (error %lu). Pico keeps running.", err);
    if (AppsStartEnabled()) AppsStartLaunch(L"");
}

// Writes one key to settings.ini, keeping every other line, then reloads and applies it
// (hotkey, startup entry, tray). The capture process reads the file at every capture.
static void WriteSetting(const wchar_t* section, const wchar_t* key, const wchar_t* value)
{
    IniDoc doc;
    IniInit(&doc);
    bool saved = EnsureSettingsFile();
    IniLoadResult lr = saved ? IniLoadFile(&doc, PathSettingsFile()) : INI_READ_ERROR;
    saved = lr == INI_OK && IniSet(&doc, section, key, value) && IniSaveFile(&doc, PathSettingsFile());
    IniFree(&doc);
    if (!saved) {
        g.lastError = PICOSHOT_ERR_SETTINGS_WRITE;
        Notify(NIIF_WARNING, L"Could not save %s=%s to %s.", key, value, PathSettingsFile());
        return;
    }
    LogDebug(L"tray menu: [%s] %s=%s", section, key, value);
    LoadAndApply();
}

// "Change save folder...": a folder picker starting in the current folder.
static void ChooseSaveFolder()
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        Notify(NIIF_WARNING, L"Could not open the folder picker.");
        return;
    }
    IFileOpenDialog* dlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg));
    if (SUCCEEDED(hr)) {
        DWORD opts = 0;
        dlg->GetOptions(&opts);
        dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        dlg->SetTitle(L"PicoShot save folder");
        wchar_t cur[MAX_PATH];
        IShellItem* start = nullptr;
        if (PathExpandFolder(g.settings.folder, cur, MAX_PATH) &&
            SUCCEEDED(SHCreateItemFromParsingName(cur, nullptr, IID_PPV_ARGS(&start)))) {
            dlg->SetFolder(start);
            start->Release();
        }
        hr = dlg->Show(g.hwnd);
        if (SUCCEEDED(hr)) {
            IShellItem* item = nullptr;
            PWSTR path = nullptr;
            if (SUCCEEDED(dlg->GetResult(&item)) && SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                WriteSetting(L"saving", L"folder", path);
                CoTaskMemFree(path);
            } else {
                Notify(NIIF_WARNING, L"That folder cannot be used for saving.");
            }
            if (item) item->Release();
        } else if (hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            Notify(NIIF_WARNING, L"The folder picker failed (0x%08lX).", (unsigned long)hr);
        }
        dlg->Release();
    } else {
        Notify(NIIF_WARNING, L"Could not open the folder picker (0x%08lX).", (unsigned long)hr);
    }
    CoUninitialize();
}

// The embedded settings.default.ini, for the values of keys missing from the user's file.
static bool LoadDefaults(IniDoc* doc)
{
    HRSRC res = FindResourceW(g.inst, MAKEINTRESOURCEW(IDR_DEFAULT_SETTINGS), RT_RCDATA);
    HGLOBAL mem = res ? LoadResource(g.inst, res) : nullptr;
    const char* data = mem ? (const char*)LockResource(mem) : nullptr;
    return data && IniLoadUtf8(doc, data, (int)SizeofResource(g.inst, res));
}

static bool HubPresent()
{
    wchar_t exe[MAX_PATH];
    wsprintfW(exe, L"%s\\Hub\\PicoHub.exe", PathExeDir());
    return GetFileAttributesW(exe) != INVALID_FILE_ATTRIBUTES;
}

// page: null for Home, or an app id (picostart, picoshot, picobar)
static void OpenHub(const wchar_t* page = nullptr)
{
    wchar_t exe[MAX_PATH], cmd[MAX_PATH + 40];
    wsprintfW(exe, L"%s\\Hub\\PicoHub.exe", PathExeDir());
    wsprintfW(cmd, page ? L"\"%s\" --page %s" : L"\"%s\"", exe, page);
    STARTUPINFOW si = { sizeof(si) };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(exe, cmd, nullptr, nullptr, FALSE, 0, nullptr, PathExeDir(), &si, &pi)) {
        Notify(NIIF_WARNING, L"Could not start Pico Hub (error %lu).", GetLastError());
        return;
    }
    AllowSetForegroundWindow(pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// PicoStart turns the stock Start menu off and on itself (it asks for admin), so Picod only
// starts it with -enable, or tells it to turn off and exit.
static void SetStart(bool on)
{
    if (on) {
        if (!AppsStartLaunch(L"-enable")) Notify(NIIF_ERROR, L"Could not start PicoStart.exe.");
    } else if (!AppsStartCommand(1) && !AppsStartLaunch(L"-disable")) {
        Notify(NIIF_ERROR, L"Could not start PicoStart.exe to turn it off.");
    }
}

static void SetTaskbar(bool on)
{
    if (!AppsSetTaskbarEnabled(on)) {
        Notify(NIIF_WARNING, L"Could not save the PicoBar setting.");
        return;
    }
    if (on) AppsTaskbarRun(L"--apply");
    else Notify(NIIF_INFO, L"PicoBar is off. The taskbar keeps its look until Explorer restarts or you sign out.");
    ApplyStartup();
}

static void OnTrayMenu()
{
    const bool startOn = AppsStartEnabled(), taskbarOn = AppsTaskbarEnabled();
    IniDoc user, defaults;
    IniInit(&user);
    IniInit(&defaults);
    bool haveUser = IniLoadFile(&user, PathSettingsFile()) == INI_OK;
    HMENU shotSettings = LoadDefaults(&defaults)
        ? SettingsMenuBuild(haveUser ? &user : nullptr, &defaults, IDM_OPEN_SETTINGS, IDM_CHOOSE_FOLDER)
        : nullptr;
    IniFree(&user);
    IniFree(&defaults);

    HMENU m = CreatePopupMenu();
    if (m) {
        AppendMenuW(m, MF_STRING | (HubPresent() ? 0 : MF_GRAYED), IDM_HUB, L"Open Pico &Hub");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (startOn ? MF_CHECKED : 0), IDM_START_ENABLED, L"Syn&Start");
        AppendMenuW(m, MF_STRING | (startOn ? 0 : MF_GRAYED), IDM_START_SETTINGS, L"    PicoStart settings");
        AppendMenuW(m, MF_STRING | (g.settings.enabled ? MF_CHECKED : 0), IDM_ENABLED, L"Syn&Shot");
        if (shotSettings) AppendMenuW(m, MF_POPUP, (UINT_PTR)shotSettings, L"    PicoShot settings");
        else AppendMenuW(m, MF_STRING, IDM_OPEN_SETTINGS, L"    PicoShot settings.ini");
        AppendMenuW(m, MF_STRING | (taskbarOn ? MF_CHECKED : 0), IDM_TASKBAR_ENABLED, L"Syn&Taskbar");
        AppendMenuW(m, MF_STRING | (HubPresent() ? 0 : MF_GRAYED), IDM_TASKBAR_SETTINGS, L"    PicoBar settings");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING | (g.settings.enabled ? 0 : MF_GRAYED), IDM_CAPTURE, L"Take s&creenshot");
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_STRING, IDM_RESTART, L"&Restart");
        AppendMenuW(m, MF_STRING, IDM_QUIT, L"E&xit");
    } else if (shotSettings) {
        DestroyMenu(shotSettings);
    }
    int cmd = TrayShowMenu(g.hwnd, m, g.settings.theme);   // destroys the submenu with it
    const wchar_t *section, *key, *value;
    switch (cmd) {
    case IDM_HUB: OpenHub(); break;
    case IDM_START_ENABLED: SetStart(!AppsStartEnabled()); break;
    case IDM_START_SETTINGS: AppsStartCommand(2); break;
    case IDM_ENABLED: SetEnabled(!g.settings.enabled); break;
    case IDM_OPEN_SETTINGS: OpenSettings(); break;
    case IDM_CHOOSE_FOLDER: ChooseSaveFolder(); break;
    case IDM_TASKBAR_ENABLED: SetTaskbar(!AppsTaskbarEnabled()); break;
    case IDM_TASKBAR_SETTINGS: OpenHub(L"picobar"); break;
    case IDM_CAPTURE: Trigger(); break;
    case IDM_RESTART: Restart(); return;
    case IDM_QUIT: CloseStart(); DestroyWindow(g.hwnd); return;
    default:
        if (SettingsMenuChoice(cmd, &section, &key, &value)) WriteSetting(section, key, value);
        break;
    }
    TrimWorkingSet();   // the menu pulls in some pages; give them back
}

// PicoStart crashed: start it again after 1, 2, then 3 seconds; after 3 crashes in a minute, stop.
static void StartCrashed()
{
    const ULONGLONG now = GetTickCount64();
    if (now - g.firstCrash > 60000) g.startCrashes = 0, g.firstCrash = now;
    if (++g.startCrashes > 3) {
        Notify(NIIF_ERROR, L"PicoStart keeps closing unexpectedly, so it was not started again. Choose Restart to try again.");
        return;
    }
    SetTimer(g.hwnd, kStartRetryTimer, 1000u * g.startCrashes, nullptr);
}

// ---- commands from Toolkit ----

static LRESULT HandleCommand(WPARAM cmd)
{
    LogDebug(L"command %u", (unsigned)cmd);
    switch (cmd) {
    case PICOSHOT_CMD_RELOAD: LoadAndApply(); return 1;
    case PICOSHOT_CMD_ENABLE: SetEnabled(true); return 1;
    case PICOSHOT_CMD_DISABLE: SetEnabled(false); return 1;
    case PICOSHOT_CMD_GET_STATUS: return Status();
    case PICOSHOT_CMD_QUIT: PostMessageW(g.hwnd, WM_CLOSE, 0, 0); return 1;
    case PICOD_CMD_START_ON: if (!AppsStartEnabled()) SetStart(true); return 1;
    case PICOD_CMD_START_OFF: if (AppsStartEnabled()) SetStart(false); return 1;
    case PICOD_CMD_START_SETTINGS: return AppsStartCommand(2) ? 1 : 0;
    case PICOD_CMD_TASKBAR_ON: SetTaskbar(true); return 1;
    case PICOD_CMD_TASKBAR_OFF: SetTaskbar(false); return 1;
    case PICOD_CMD_TASKBAR_APPLY: if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply"); return 1;
    case PICOSHOT_CMD_GET_VERSION:
        return (PICOSHOT_VERSION_MAJOR << 16) | (PICOSHOT_VERSION_MINOR << 8) | PICOSHOT_VERSION_PATCH;
    case PICOSHOT_CMD_INTERNAL_ALREADY_RUNNING:
        Notify(NIIF_INFO, L"Pico is already running. Press %s to take a screenshot.", g.settings.hotkeyText);
        return 1;
    default: return 0;   // includes the reserved CAPTURE
    }
}

// Error text from PicoShot.exe. The payload is copied and terminated before use.
static LRESULT OnNotify(const COPYDATASTRUCT* cd)
{
    if (!cd->lpData || cd->cbData != sizeof(PicoShotNotify)) return 0;
    PicoShotNotify n;
    CopyMemory(&n, cd->lpData, sizeof(n));
    n.text[255] = 0;
    DWORD flags = n.level == PICOSHOT_NOTIFY_ERROR ? NIIF_ERROR
                : n.level == PICOSHOT_NOTIFY_WARNING ? NIIF_WARNING : NIIF_INFO;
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
        if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");   // PicoStart hooks the new explorer itself
        LogDebug(L"TaskbarCreated: tray icon added again");
        return 0;
    }
    if (msg == g.openStartMsg && msg) {   // the Win key found no PicoStart menu
        if (AppsStartEnabled()) AppsStartLaunch(L"-hooked -show");
        return 0;
    }
    switch (msg) {
    case WM_TIMER:
        if (wp == kStartRetryTimer) {
            KillTimer(hwnd, kStartRetryTimer);
            if (AppsStartEnabled()) AppsStartLaunch(L"");
        }
        return 0;
    case WM_HOTKEY:
        if (wp == PICOSHOT_HOTKEY_ID) Trigger();
        return 0;
    case WM_PICOSHOT_TRIGGER:
        Trigger();
        return 0;
    case WM_PICOSHOT_TRAY:
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_LBUTTONUP) OnTrayMenu();
        return 0;
    case WM_COPYDATA: {
        const COPYDATASTRUCT* cd = (const COPYDATASTRUCT*)lp;
        if (cd->dwData == PICOSHOT_CMD_INTERNAL_NOTIFY) return OnNotify(cd);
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
    HWND hwnd = FindWindowW(PICOSHOT_DAEMON_WINDOW_CLASS, nullptr);
    if (!hwnd) return 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid);
    DWORD_PTR result = 0;
    SendMessageTimeoutW(hwnd, RegisterWindowMessageW(PICOSHOT_COMMAND_MESSAGE), PICOSHOT_CMD_QUIT, 0,
                        SMTO_ABORTIFHUNG, 5000, &result);
    DWORD wait = p ? WaitForSingleObject(p, 5000) : WAIT_OBJECT_0;
    if (p) CloseHandle(p);
    return wait == WAIT_OBJECT_0 ? 0 : 1;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int)
{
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
        MessageBoxW(nullptr, L"Pico could not find its settings folder (%APPDATA%).", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }
    if (argv) LocalFree(argv);
    if (quit) return QuitRunning();
    if (uninstall) {
        // Settings and screenshots stay; the uninstaller asks about user data itself.
        int r = QuitRunning();
        return StartupApply(false) ? r : 1;
    }
    g.instanceMutex = CreateMutexW(nullptr, FALSE, PICOSHOT_DAEMON_MUTEX);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(PICOSHOT_DAEMON_WINDOW_CLASS, nullptr);
        DWORD_PTR r;
        if (other)
            SendMessageTimeoutW(other, RegisterWindowMessageW(PICOSHOT_COMMAND_MESSAGE),
                                PICOSHOT_CMD_INTERNAL_ALREADY_RUNNING, 0, SMTO_ABORTIFHUNG, 2000, &r);
        return 0;
    }

    g.commandMsg = RegisterWindowMessageW(PICOSHOT_COMMAND_MESSAGE);
    g.taskbarCreatedMsg = RegisterWindowMessageW(L"TaskbarCreated");
    g.openStartMsg = RegisterWindowMessageW(PICOD_OPEN_START_MESSAGE);

    WNDCLASSW wc = {};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = PICOSHOT_DAEMON_WINDOW_CLASS;
    // Hidden top-level window, not HWND_MESSAGE: message-only windows miss the
    // TaskbarCreated broadcast, and FindWindow does not see them.
    if (!RegisterClassW(&wc) ||
        !(g.hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, PICOSHOT_DAEMON_WINDOW_CLASS, kTitle, WS_POPUP,
                                   0, 0, 0, 0, nullptr, nullptr, inst, nullptr))) {
        MessageBoxW(nullptr, L"Pico could not start (window creation failed).", kTitle, MB_OK | MB_ICONERROR);
        return 1;
    }

    TrayAdd(g.hwnd);
    LoadAndApply();
    if (AppsStartEnabled() && !AppsStartLaunch(L"")) Notify(NIIF_ERROR, L"Could not start PicoStart.exe.");
    if (AppsTaskbarEnabled()) AppsTaskbarRun(L"--apply");
    TrimWorkingSet();

    // Messages, plus PicoStart and the capture process while they run. Idle, this blocks with no CPU.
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
