// PicoShot.exe: the capture process. Started by the daemon on each hotkey press; exits when
// the capture is finished or cancelled, which returns all its memory to Windows.
//
// Order matters for speed and for the frozen-frame feel (PLAN.md 3.2):
//   1. read settings.ini
//   2. grab every monitor, before any window exists
//   3. show the overlay (GDI; WIC is delay-loaded and maps only at export)
//   4. after the user finishes: crop, free the frames, encode, copy and save
//
// Command line:
//   --capture              start a capture (the daemon always passes it)
//   --t0 <qpc>             QueryPerformanceCounter at the hotkey press, for latency logging
//   --settings <path>      use another settings.ini (development and tests)
#include <windows.h>
#include <shellapi.h>
#include <objbase.h>
#include <psapi.h>
#include <stdlib.h>
#include "app/overlay.h"
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "common/settings.h"
#include "core/capture.h"
#include "core/export.h"
#include "core/filename.h"
#include "core/winlist.h"

static unsigned Ms(long long from, long long to, long long freq)
{
    return from && to > from ? (unsigned)((to - from) * 1000 / freq) : 0;
}

// Errors go to the daemon, which shows them as tray notifications. Without a daemon
// (PicoShot.exe started by hand) a message box shows them.
static void NotifyUser(unsigned level, const wchar_t* fmt, ...)
{
    PicoShotNotify n = {};
    n.level = level;
    wchar_t full[1025];   // wvsprintfW writes at most 1024 characters
    va_list a;
    va_start(a, fmt);
    wvsprintfW(full, fmt, a);
    va_end(a);
    lstrcpynW(n.text, full, ARRAYSIZE(n.text));   // a long path is cut, never overflows
    if (level != PICOSHOT_NOTIFY_INFO) LogError(L"%s", n.text);
    HWND daemon = FindWindowW(PICOSHOT_DAEMON_WINDOW_CLASS, nullptr);
    if (daemon) {
        COPYDATASTRUCT cd = { PICOSHOT_CMD_INTERNAL_NOTIFY, sizeof(n), &n };
        DWORD_PTR r = 0;
        if (SendMessageTimeoutW(daemon, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 2000, &r) && r == 1) return;
    }
    MessageBoxW(nullptr, n.text, L"PicoShot",
                MB_OK | MB_TOPMOST | MB_SETFOREGROUND |
                    (level == PICOSHOT_NOTIFY_ERROR ? MB_ICONERROR : MB_ICONWARNING));
}

static const wchar_t* ModeName(int mode)
{
    return mode == MODE_WINDOW ? L"window" : mode == MODE_FULLSCREEN ? L"fullscreen" : L"region";
}

// state.ini [capture] last_mode: what remember_last_mode restores. Kept out of
// settings.ini so PicoShot never rewrites the user's settings on its own.
static int LoadLastMode(int fallback)
{
    IniDoc doc;
    IniInit(&doc);
    int mode = fallback;
    wchar_t v[32];
    if (IniLoadFile(&doc, PathStateFile()) == INI_OK && IniGet(&doc, L"capture", L"last_mode", v, 32)) {
        for (int m = MODE_REGION; m <= MODE_FULLSCREEN; m++)
            if (!lstrcmpiW(v, ModeName(m))) mode = m;
    }
    IniFree(&doc);
    return mode;
}

static void SaveLastMode(int mode)
{
    IniDoc doc;
    IniInit(&doc);
    IniLoadFile(&doc, PathStateFile());   // missing is fine: the file is created
    if (!IniSet(&doc, L"capture", L"last_mode", ModeName(mode)) || !IniSaveFile(&doc, PathStateFile()))
        LogError(L"could not write %s", PathStateFile());   // losing the last mode is harmless
    IniFree(&doc);
}

static const wchar_t* ExtFor(int format)
{
    return format == FORMAT_JPG ? L"jpg" : format == FORMAT_BMP ? L"bmp" : L"png";
}

// Saves into [saving] folder (plus yyyy-MM when subfolder_by_date). Returns true on success.
static bool SaveCapture(const Settings& s, const EncodedImage& bytes, const NameTokens& tokens, wchar_t* outPath)
{
    wchar_t dir[MAX_PATH];
    if (!PathExpandFolder(s.folder, dir, MAX_PATH)) {
        NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not saved: the save folder \"%s\" could not be resolved.", s.folder);
        return false;
    }
    if (s.subfolderByDate) {
        wchar_t sub[8];
        DateSubfolder(&tokens.time, sub);
        if (lstrlenW(dir) + 1 + lstrlenW(sub) >= MAX_PATH) {
            NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not saved: the save folder path is too long.");
            return false;
        }
        lstrcatW(dir, L"\\");
        lstrcatW(dir, sub);
    }
    if (!PathEnsureDir(dir)) {
        NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not saved: the folder %s could not be created.", dir);
        return false;
    }
    const void* p = GlobalLock(bytes.mem);
    DWORD err = p ? SaveUnique(dir, s.filenamePattern, &tokens, ExtFor(s.format), p, bytes.size, outPath, MAX_PATH)
                  : ERROR_NOT_ENOUGH_MEMORY;
    if (p) GlobalUnlock(bytes.mem);
    if (err != ERROR_SUCCESS) {
        NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not saved to %s (error %lu).", dir, err);
        return false;
    }
    LogDebug(L"saved %s", outPath);
    return true;
}

static void Export(const Settings& s, OverlayAction action, const Image& img, const NameTokens& tokens)
{
    bool copy = action == OVERLAY_COPY || (action == OVERLAY_CONFIRM && (s.onConfirm & ACTION_COPY));
    // auto_save: every capture that ends with Copy or Confirm is also saved.
    bool save = (action == OVERLAY_CONFIRM && (s.onConfirm & ACTION_SAVE)) || s.autoSave;
    if (!copy && !save) return;

    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    EncodedImage file = {};
    if (save) {
        HRESULT hr = EncodeImage(&img, s.format, s.jpegQuality, &file);
        if (FAILED(hr)) {
            NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not saved: encoding failed (0x%08lX).", (unsigned long)hr);
        } else {
            wchar_t path[MAX_PATH];
            SaveCapture(s, file, tokens, path);
        }
    }
    if (copy) {
        // PNG bytes made for the file are reused for the clipboard.
        const EncodedImage* png = (save && s.format == FORMAT_PNG && file.mem) ? &file : nullptr;
        ClipResult r = ClipboardPutImage(OverlayOwnerWindow(), &img, s.clipboardFormats, png);
        if (r == CLIP_BUSY)
            NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not copied: another program is holding the clipboard.");
        else if (r == CLIP_FAILED)
            NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not copied: the clipboard did not accept the image.");
    }
    EncodedFree(&file);
    if (SUCCEEDED(co)) CoUninitialize();
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    LARGE_INTEGER tMain, freq;
    QueryPerformanceCounter(&tMain);
    QueryPerformanceFrequency(&freq);

    // A second press while a capture is open does nothing.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, PICOSHOT_CAPTURE_MUTEX);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* settingsOverride = nullptr;
    long long t0 = 0;
    for (int i = 1; argv && i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--t0") && i + 1 < argc) t0 = _wtoi64(argv[++i]);
        else if (!lstrcmpiW(argv[i], L"--settings") && i + 1 < argc) settingsOverride = argv[++i];
    }
    if (!PathsInit(settingsOverride)) {
        MessageBoxW(nullptr, L"PicoShot could not find the AppData folder.", L"PicoShot", MB_OK | MB_ICONERROR);
        return 1;
    }

    // The daemon already reports settings problems; here invalid values just use defaults.
    Settings s;
    SettingsDefaults(&s);
    IniDoc doc;
    IniInit(&doc);
    if (IniLoadFile(&doc, PathSettingsFile()) == INI_OK) {
        SettingsReport rep;
        SettingsLoad(&s, &doc, &rep);
    }
    IniFree(&doc);
    LogSetLevel(s.logLevel);

    SYSTEMTIME now;
    GetLocalTime(&now);
    static MonitorFrame frames[kMaxMonitors];
    LARGE_INTEGER tGrab;
    int count = GdiCaptureBackend()->GrabAll(frames, kMaxMonitors, s.includeCursor);
    QueryPerformanceCounter(&tGrab);
    if (count == 0) {
        NotifyUser(PICOSHOT_NOTIFY_ERROR, L"PicoShot could not capture the screen.");
        return 1;
    }
    if (argv) LocalFree(argv);

    // The window list is built before the overlay exists, so the overlay is never in it.
    static WindowItem windows[kMaxWindows];
    RECT bounds = {};
    for (int i = 0; i < count; i++) UnionRect(&bounds, &bounds, &frames[i].rc);
    LARGE_INTEGER tWin;
    int windowCount = WindowsEnumerate(windows, kMaxWindows, bounds);
    QueryPerformanceCounter(&tWin);

    int startMode = s.rememberLastMode ? LoadLastMode(s.defaultMode) : s.defaultMode;
    OverlayInput oin = { frames, count, windows, windowCount, &s, startMode };
    OverlayResult res;
    OverlayAction action = OverlayRun(&oin, &res);
    RECT sel = res.selection;
    LogDebug(L"timing: spawn %u ms, grab %u ms, window list %u ms (%d windows), overlay visible %u ms after the "
             L"hotkey (%u ms after main), foreground step %d",
             Ms(t0, tMain.QuadPart, freq.QuadPart), Ms(tMain.QuadPart, tGrab.QuadPart, freq.QuadPart),
             Ms(tGrab.QuadPart, tWin.QuadPart, freq.QuadPart), windowCount,
             Ms(t0, res.shown.QuadPart, freq.QuadPart), Ms(tMain.QuadPart, res.shown.QuadPart, freq.QuadPart),
             res.foregroundStep);
    LogDebug(L"modes: start %s, end %s", ModeName(startMode), ModeName(res.mode));
    if (s.rememberLastMode && action != OVERLAY_FAILED && res.mode != startMode) SaveLastMode(res.mode);
    for (int i = 0; i < count; i++)
        LogDebug(L"monitor %d: %d,%d %dx%d, %u dpi%s", i + 1, frames[i].rc.left, frames[i].rc.top, frames[i].img.w,
                 frames[i].img.h, frames[i].dpi, frames[i].primary ? L", primary" : L"");
    if (action == OVERLAY_FAILED)
        NotifyUser(PICOSHOT_NOTIFY_ERROR, L"PicoShot could not open the capture overlay.");

    OverlayReleaseGraphics();
    if (action == OVERLAY_CONFIRM || action == OVERLAY_COPY) {
        NameTokens tokens = { now, ModeName(res.mode), FramesBestMonitor(frames, count, sel) };
        Image img;
        bool cropped = FramesCrop(frames, count, sel, &img);
        FramesFree(frames, count);   // the crop is all that is needed from here on
        count = 0;
        if (cropped) {
            LogDebug(L"selection %d,%d %dx%d", sel.left, sel.top, img.w, img.h);
            Export(s, action, img, tokens);
            ImageFree(&img);
        } else {
            NotifyUser(PICOSHOT_NOTIFY_ERROR, L"Screenshot not copied or saved: out of memory.");
        }
    }

    PROCESS_MEMORY_COUNTERS pmc = { sizeof(pmc) };
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        LogDebug(L"exit: action %d, peak commit %lu KB, peak working set %lu KB", (int)action,
                 (unsigned long)(pmc.PeakPagefileUsage / 1024), (unsigned long)(pmc.PeakWorkingSetSize / 1024));
    FramesFree(frames, count);
    OverlayDestroy();
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return action == OVERLAY_FAILED ? 1 : 0;
}
