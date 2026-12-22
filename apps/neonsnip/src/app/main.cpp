// NeonSnip.exe: the capture process. Started by the daemon on each hotkey press; exits when
// the capture is finished or cancelled, which returns all its memory to Windows.
//
// Order matters for speed and for the frozen-frame feel:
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
#include "app/saveas.h"
#include "app/toast.h"
#include "tools/render.h"
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "appid.h"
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
// (NeonSnip.exe started by hand) a message box shows them.
void NotifyUser(unsigned level, const wchar_t* fmt, ...)
{
    NeonSnipNotify n = {};
    n.level = level;
    wchar_t full[1025];   // wvsprintfW writes at most 1024 characters
    va_list a;
    va_start(a, fmt);
    wvsprintfW(full, fmt, a);
    va_end(a);
    lstrcpynW(n.text, full, ARRAYSIZE(n.text));   // a long path is cut, never overflows
    if (level != NEONSNIP_NOTIFY_INFO) LogError(L"%s", n.text);
    HWND daemon = FindWindowW(NEONSNIP_DAEMON_WINDOW_CLASS, nullptr);
    if (daemon) {
        COPYDATASTRUCT cd = { NEONSNIP_CMD_INTERNAL_NOTIFY, sizeof(n), &n };
        DWORD_PTR r = 0;
        if (SendMessageTimeoutW(daemon, WM_COPYDATA, 0, (LPARAM)&cd, SMTO_ABORTIFHUNG, 2000, &r) && r == 1) return;
    }
    MessageBoxW(nullptr, n.text, L"NeonSnip",
                MB_OK | MB_TOPMOST | MB_SETFOREGROUND |
                    (level == NEONSNIP_NOTIFY_ERROR ? MB_ICONERROR : MB_ICONWARNING));
}

static const wchar_t* ModeName(int mode)
{
    return mode == MODE_WINDOW ? L"window" : mode == MODE_FULLSCREEN ? L"fullscreen" : L"region";
}

// state.ini: what NeonSnip remembers between captures. [capture] last_mode is what
// remember_last_mode restores; [annotation] custom_color is the custom color swatch, and
// text_font, text_size, text_bold, text_italic, text_underline the text format bar.
// Kept out of settings.ini so NeonSnip never rewrites the user's settings on its own.
struct AppState {
    int lastMode;          // -1 if none
    DWORD customColor;
    wchar_t saveAsFolder[MAX_PATH];   // [saving] last_save_as_folder, empty if none
    TextStyle text;        // size 0: [annotation] font_size
};

static bool SameText(const TextStyle& a, const TextStyle& b)
{
    return !lstrcmpW(a.face, b.face) && a.size == b.size && a.bold == b.bold && a.italic == b.italic &&
           a.underline == b.underline;
}
static const DWORD kDefaultCustomColor = 0xFFFFFF;

static AppState LoadState()
{
    AppState st = {};
    st.lastMode = -1;
    st.customColor = kDefaultCustomColor;
    IniDoc doc;
    IniInit(&doc);
    wchar_t v[32];
    if (IniLoadFile(&doc, PathStateFile()) == INI_OK) {
        if (IniGet(&doc, L"capture", L"last_mode", v, 32))
            for (int m = MODE_REGION; m <= MODE_FULLSCREEN; m++)
                if (!lstrcmpiW(v, ModeName(m))) st.lastMode = m;
        COLORREF c;
        if (IniGet(&doc, L"annotation", L"custom_color", v, 32) && ParseHexColor(v, &c)) st.customColor = c;
        IniGet(&doc, L"saving", L"last_save_as_folder", st.saveAsFolder, MAX_PATH);
        IniGet(&doc, L"annotation", L"text_font", st.text.face, LF_FACESIZE);
        if (IniGet(&doc, L"annotation", L"text_size", v, 32)) st.text.size = _wtoi(v);
        if (IniGet(&doc, L"annotation", L"text_bold", v, 32)) st.text.bold = !lstrcmpiW(v, L"true");
        if (IniGet(&doc, L"annotation", L"text_italic", v, 32)) st.text.italic = !lstrcmpiW(v, L"true");
        if (IniGet(&doc, L"annotation", L"text_underline", v, 32)) st.text.underline = !lstrcmpiW(v, L"true");
    }
    IniFree(&doc);
    return st;
}

// Writes the values that differ from old. Losing them is harmless, so a failure is only logged.
static void SaveState(const AppState& old, const AppState& now)
{
    bool folderChanged = lstrcmpW(old.saveAsFolder, now.saveAsFolder) != 0;
    bool textChanged = !SameText(old.text, now.text);
    if (old.lastMode == now.lastMode && old.customColor == now.customColor && !folderChanged && !textChanged) return;
    IniDoc doc;
    IniInit(&doc);
    IniLoadFile(&doc, PathStateFile());   // missing is fine: the file is created
    bool ok = true;
    if (now.lastMode >= 0 && now.lastMode != old.lastMode)
        ok = IniSet(&doc, L"capture", L"last_mode", ModeName(now.lastMode));
    if (ok && now.customColor != old.customColor) {
        wchar_t hex[8];
        wsprintfW(hex, L"#%06X", now.customColor & 0xFFFFFF);
        ok = IniSet(&doc, L"annotation", L"custom_color", hex);
    }
    if (ok && folderChanged) ok = IniSet(&doc, L"saving", L"last_save_as_folder", now.saveAsFolder);
    if (ok && textChanged) {
        wchar_t size[12];
        wsprintfW(size, L"%d", now.text.size);
        ok = IniSet(&doc, L"annotation", L"text_font", now.text.face) && IniSet(&doc, L"annotation", L"text_size", size) &&
             IniSet(&doc, L"annotation", L"text_bold", now.text.bold ? L"true" : L"false") &&
             IniSet(&doc, L"annotation", L"text_italic", now.text.italic ? L"true" : L"false") &&
             IniSet(&doc, L"annotation", L"text_underline", now.text.underline ? L"true" : L"false");
    }
    if (!ok || !IniSaveFile(&doc, PathStateFile())) LogError(L"could not write %s", PathStateFile());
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
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved: the save folder \"%s\" could not be resolved.", s.folder);
        return false;
    }
    if (s.subfolderByDate) {
        wchar_t sub[8];
        DateSubfolder(&tokens.time, sub);
        if (lstrlenW(dir) + 1 + lstrlenW(sub) >= MAX_PATH) {
            NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved: the save folder path is too long.");
            return false;
        }
        lstrcatW(dir, L"\\");
        lstrcatW(dir, sub);
    }
    if (!PathEnsureDir(dir)) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved: the folder %s could not be created.", dir);
        return false;
    }
    const void* p = GlobalLock(bytes.mem);
    DWORD err = p ? SaveUnique(dir, s.filenamePattern, &tokens, ExtFor(s.format), p, bytes.size, outPath, MAX_PATH)
                  : ERROR_NOT_ENOUGH_MEMORY;
    if (p) GlobalUnlock(bytes.mem);
    if (err != ERROR_SUCCESS) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved to %s (error %lu).", dir, err);
        return false;
    }
    LogDebug(L"saved %s", outPath);
    return true;
}

struct ExportOutcome {
    bool copied, saved;
    wchar_t path[MAX_PATH];   // the saved file
};

// Every export copies. Save (button, Ctrl+S) also saves to the folder, and so does any
// export with auto_save=true or on_confirm containing save. Save As is SaveAsDialog.
static void Export(const Settings& s, OverlayAction action, const Image& img, const NameTokens& tokens,
                   ExportOutcome* out)
{
    bool copy = true;
    bool save = action == OVERLAY_SAVE || s.autoSave || (s.onConfirm & ACTION_SAVE);

    HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    EncodedImage file = {};
    HRESULT encoded = save ? EncodeImage(&img, s.format, s.jpegQuality, &file) : E_FAIL;
    // The clipboard comes before the file: a slow or full disk must not hold up a paste.
    if (copy) {
        // PNG bytes made for the file are reused for the clipboard.
        const EncodedImage* png = (save && s.format == FORMAT_PNG && file.mem) ? &file : nullptr;
        ClipResult r = ClipboardPutImage(OverlayOwnerWindow(), &img, s.clipboardFormats, png);
        out->copied = r == CLIP_OK;
        if (r == CLIP_BUSY)
            NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not copied: another program is holding the clipboard.");
        else if (r == CLIP_FAILED)
            NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not copied: the clipboard did not accept the image.");
    }
    if (save) {
        if (FAILED(encoded))
            NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not saved: encoding failed (0x%08lX).", (unsigned long)encoded);
        else
            out->saved = SaveCapture(s, file, tokens, out->path);
    }
    EncodedFree(&file);
    if (SUCCEEDED(co)) CoUninitialize();
}

// play_sound: the system notification sound. winmm.dll loads only when a sound plays.
static void PlayDoneSound(bool wait)
{
    typedef BOOL(WINAPI * PlaySoundFn)(LPCWSTR, HMODULE, DWORD);
    static PlaySoundFn play;
    if (!play) {
        HMODULE winmm = LoadLibraryExW(L"winmm.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        play = winmm ? (PlaySoundFn)(void*)GetProcAddress(winmm, "PlaySoundW") : nullptr;
        if (!play) {
            LogError(L"play_sound: winmm.dll is not available");
            return;
        }
    }
    const DWORD kAlias = 0x00010000, kAsync = 0x0001, kNoDefault = 0x0002;   // SND_ALIAS, SND_ASYNC, SND_NODEFAULT
    play(L"SystemNotification", nullptr, kAlias | kNoDefault | (wait ? 0 : kAsync));
}

// After a copy or save: open_folder_after_save and show_toast. The sound plays later, when
// the capture is closing, unless the overlay stays open (now).
static void Feedback(const Settings& s, const ExportOutcome& o, const Image* img, RECT monitor, UINT dpi, bool soundNow)
{
    if (!o.copied && !o.saved) return;
    if (o.saved && s.openFolderAfterSave) ShowInFolder(o.path);
    if (soundNow && s.playSound) PlayDoneSound(false);
    if (s.showToast) {
        const wchar_t* title = o.copied && o.saved ? L"Copied and saved" : o.copied ? L"Copied to clipboard" : L"Saved";
        ToastShow(title, o.saved ? o.path : nullptr, img, monitor, dpi, s.toastDurationMs);
    }
}

// What the export inside the overlay needs (Save As, Copy that keeps the overlay open).
struct ExportCtx {
    const Settings* s;
    const MonitorFrame* frames;
    int count;
    SYSTEMTIME time;
    AppState* state;
    bool soundPending;   // an export that closed the overlay still owes its sound
};

static bool ExportNow(OverlayAction action, const OverlayResult* now, void* p)
{
    ExportCtx* c = (ExportCtx*)p;
    const Settings& s = *c->s;
    RECT sel = now->selection;
    int best = FramesBestMonitor(c->frames, c->count, sel);
    NameTokens tokens = { c->time, ModeName(now->mode), best };
    Image img;
    if (!FramesCrop(c->frames, c->count, sel, &img)) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not copied or saved: out of memory.");
        return false;
    }
    if (now->shapeCount > 0 && !RenderShapes(now->shapes, now->shapeCount, &img, POINT{ sel.left, sel.top }))
        NotifyUser(NEONSNIP_NOTIFY_WARNING, L"Some annotations could not be drawn: out of memory.");
    ExportOutcome o = {};
    bool close = false;
    if (action == OVERLAY_SAVE_AS) {
        HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        wchar_t folder[MAX_PATH] = L"";
        if (s.saveAsRememberLastFolder) lstrcpynW(folder, c->state->saveAsFolder, MAX_PATH);
        POINT center = { (sel.left + sel.right) / 2, (sel.top + sel.bottom) / 2 };
        EncodedImage png = {};
        SaveAsResult r = SaveAsDialog(OverlayWindowAt(center), s, img, tokens, folder, o.path, &png);
        if (SUCCEEDED(co)) CoUninitialize();
        o.saved = r == SAVEAS_SAVED;
        if (o.saved) {   // a saved screenshot is always on the clipboard too
            ClipResult cr = ClipboardPutImage(OverlayOwnerWindow(), &img, s.clipboardFormats, &png);
            EncodedFree(&png);
            o.copied = cr == CLIP_OK;
            if (cr != CLIP_OK) NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Saved, but not copied: the clipboard was busy or refused it.");
        }
        if (o.saved && s.saveAsRememberLastFolder) lstrcpynW(c->state->saveAsFolder, folder, MAX_PATH);
        close = o.saved && s.closeAfterSave;
        LogDebug(L"save as: %s", r == SAVEAS_SAVED ? L"saved" : r == SAVEAS_CANCELLED ? L"cancelled" : L"failed");
    } else {
        Export(s, action, img, tokens, &o);
        LogDebug(L"copy: overlay stays open, copied %d, saved %d", o.copied ? 1 : 0, o.saved ? 1 : 0);
    }
    const MonitorFrame& m = c->frames[best - 1];
    Feedback(s, o, &img, m.rc, m.dpi, !close);
    ImageFree(&img);
    if (close && (o.copied || o.saved)) c->soundPending = true;   // played once the overlay is gone
    return close;
}

// --standby <neond pid>: Neond keeps one capture process waiting, so a capture is never a brand-new process.
// Task Manager shows a process seen in its first moments as a loose "NeonTools.exe" row outside the NeonTools
// group, and the capture freezes the screen in exactly those moments. False: Neond is gone, so exit.
static bool WaitForGo()
{
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    DWORD neond = 0;
    for (int i = 1; argv && i + 1 < argc; i++)
        if (!lstrcmpiW(argv[i], L"--standby")) neond = (DWORD)_wtoi(argv[i + 1]);
    if (argv) LocalFree(argv);
    if (!neond) return true;
    wchar_t name[64];
    wsprintfW(name, NEONSNIP_STANDBY_EVENT_FMT, neond);
    HANDLE wait[2] = { OpenEventW(SYNCHRONIZE, FALSE, name), OpenProcess(SYNCHRONIZE, FALSE, neond) };
    if (!wait[0] || !wait[1]) return false;
    SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);   // idle at well under 1 MB
    return WaitForMultipleObjects(2, wait, FALSE, INFINITE) == WAIT_OBJECT_0;
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    NeonSetAppId();   // groups this capture with Neond in Task Manager
    if (!WaitForGo()) return 0;
    LARGE_INTEGER tMain, freq;
    QueryPerformanceCounter(&tMain);
    QueryPerformanceFrequency(&freq);

    // A second press while a capture is open does nothing.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, NEONSNIP_CAPTURE_MUTEX);
    if (!mutex || GetLastError() == ERROR_ALREADY_EXISTS) return 0;

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    const wchar_t* settingsOverride = nullptr;
    long long t0 = tMain.QuadPart;   // a standby capture has no --t0: it starts at the go signal
    for (int i = 1; argv && i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--t0") && i + 1 < argc) t0 = _wtoi64(argv[++i]);
        else if (!lstrcmpiW(argv[i], L"--settings") && i + 1 < argc) settingsOverride = argv[++i];
    }
    if (!PathsInit(settingsOverride)) {
        MessageBoxW(nullptr, L"NeonSnip could not find the AppData folder.", L"NeonSnip", MB_OK | MB_ICONERROR);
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
    ToastCloseOthers();   // a toast of the previous capture must not be in this one
    static MonitorFrame frames[kMaxMonitors];
    LARGE_INTEGER tGrab;
    int count = GdiCaptureBackend()->GrabAll(frames, kMaxMonitors, s.includeCursor);
    QueryPerformanceCounter(&tGrab);
    if (count == 0) {
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"NeonSnip could not capture the screen.");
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

    AppState state = LoadState();
    AppState current = state;   // Save As updates the folder while the overlay is open
    int startMode = s.rememberLastMode && state.lastMode >= 0 ? state.lastMode : s.defaultMode;
    ExportCtx ctx = { &s, frames, count, now, &current, false };
    OverlayInput oin = { frames, count, windows, windowCount, &s, startMode, state.customColor, ExportNow, &ctx, state.text };
    if (oin.textStyle.size <= 0) oin.textStyle.size = s.fontSize;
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
    // Paint cost in microseconds, after the first frame: hover, drag and drawing repaints.
    LogDebug(L"paint: %d paints, %u us average, %u us max, %d shapes", res.paints,
             res.paints ? (unsigned)(res.paintTicks * 1000000 / freq.QuadPart / res.paints) : 0,
             (unsigned)(res.paintMaxTicks * 1000000 / freq.QuadPart), res.shapeCount);
    if (action != OVERLAY_FAILED) {
        AppState next = current;
        if (s.rememberLastMode && res.mode != startMode) next.lastMode = res.mode;
        next.customColor = res.customColor;
        next.text = res.textStyle;
        SaveState(state, next);
    }
    for (int i = 0; i < count; i++)
        LogDebug(L"monitor %d: %d,%d %dx%d, %u dpi%s", i + 1, frames[i].rc.left, frames[i].rc.top, frames[i].img.w,
                 frames[i].img.h, frames[i].dpi, frames[i].primary ? L", primary" : L"");
    if (action == OVERLAY_FAILED)
        NotifyUser(NEONSNIP_NOTIFY_ERROR, L"NeonSnip could not open the capture overlay.");

    OverlayReleaseGraphics();
    ExportOutcome outcome = {};
    // OVERLAY_SAVE_AS only arrives here without an export callback; it then saves to the folder.
    if (action == OVERLAY_CONFIRM || action == OVERLAY_COPY || action == OVERLAY_SAVE || action == OVERLAY_SAVE_AS) {
        int best = FramesBestMonitor(frames, count, sel);
        NameTokens tokens = { now, ModeName(res.mode), best };
        RECT monRc = frames[best - 1].rc;
        UINT monDpi = frames[best - 1].dpi;
        for (int i = 0; i < count; i++) {   // freed before the crop exists, so they do not add to the peak
            RECT t;
            if (!IntersectRect(&t, &frames[i].rc, &sel)) ImageFree(&frames[i].img);
        }
        Image img;
        bool cropped = FramesCrop(frames, count, sel, &img);
        FramesFree(frames, count);   // the crop is all that is needed from here on
        count = 0;
        if (cropped && res.shapeCount > 0) {
            LARGE_INTEGER a, b;
            QueryPerformanceCounter(&a);
            if (!RenderShapes(res.shapes, res.shapeCount, &img, POINT{ sel.left, sel.top }))
                NotifyUser(NEONSNIP_NOTIFY_WARNING, L"Some annotations could not be drawn: out of memory.");
            QueryPerformanceCounter(&b);
            LogDebug(L"annotations: %d shapes drawn in %u ms", res.shapeCount, Ms(a.QuadPart, b.QuadPart, freq.QuadPart));
        }
        if (cropped) {
            LogDebug(L"selection %d,%d %dx%d", sel.left, sel.top, img.w, img.h);
            Export(s, action == OVERLAY_SAVE_AS ? OVERLAY_SAVE : action, img, tokens, &outcome);
            Feedback(s, outcome, &img, monRc, monDpi, false);
            ImageFree(&img);
        } else {
            NotifyUser(NEONSNIP_NOTIFY_ERROR, L"Screenshot not copied or saved: out of memory.");
        }
    }

    PROCESS_MEMORY_COUNTERS pmc = { sizeof(pmc) };
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        LogDebug(L"exit: action %d, peak commit %lu KB, peak working set %lu KB", (int)action,
                 (unsigned long)(pmc.PeakPagefileUsage / 1024), (unsigned long)(pmc.PeakWorkingSetSize / 1024));
    FramesFree(frames, count);
    OverlayDestroy();
    // The next capture may start while the sound plays or the toast shows.
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    if (s.playSound && (outcome.copied || outcome.saved || ctx.soundPending)) PlayDoneSound(!s.showToast);
    ToastRunUntilClosed();
    return action == OVERLAY_FAILED ? 1 : 0;
}
