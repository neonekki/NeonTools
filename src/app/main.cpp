// PicoShot.exe: the capture process.
//
// Phase 1 placeholder. It proves the spawn path from the daemon: single instance through
// Local\PicoShotCapture, the --t0 latency stamp, and exit when done. Phase 2 replaces the
// message box with the frozen-screen overlay.
#include <windows.h>
#include <shellapi.h>
#include <stdlib.h>
#include "common/log.h"
#include "common/paths.h"
#include "common/protocol.h"
#include "common/settings.h"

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
    bool capture = false;
    for (int i = 1; argv && i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--capture")) capture = true;
        else if (!lstrcmpiW(argv[i], L"--t0") && i + 1 < argc) t0 = _wtoi64(argv[++i]);
        else if (!lstrcmpiW(argv[i], L"--settings") && i + 1 < argc) settingsOverride = argv[++i];
    }
    PathsInit(settingsOverride);
    if (argv) LocalFree(argv);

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

    unsigned spawnMs = t0 ? (unsigned)((tMain.QuadPart - t0) * 1000 / freq.QuadPart) : 0;
    LogDebug(L"capture placeholder started, %u ms after the hotkey", spawnMs);

    wchar_t text[256];
    wsprintfW(text, L"PicoShot capture placeholder (Phase 1).\n\nStarted %u ms after the hotkey.%s",
              spawnMs, capture ? L"" : L"\n(started without --capture)");
    MessageBoxW(nullptr, text, L"PicoShot", MB_OK | MB_ICONINFORMATION | MB_TOPMOST | MB_SETFOREGROUND);

    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return 0;
}
