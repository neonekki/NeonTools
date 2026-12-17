# Architecture

PicoShot is two executables and one settings file. The split keeps idle cost near zero: the resident process is tiny, and the process that holds screen frames exits after every capture, which returns all its memory to Windows.

```
PicoShotd.exe   resident listener: hotkey, tray icon, commands, start-with-Windows
PicoShot.exe    capture process: freeze, overlay, annotate, copy and save, then exit
%APPDATA%\PicoShot\settings.ini   shared by both, and by Toolkit
```

Status: Phase 1 is built. PicoShot.exe is a placeholder that shows a message box. Phase 2 replaces it with the capture overlay.

## Code layout

```
src/common/   settings parser and model, paths, hotkey strings, log, protocol numbers. No UI.
src/daemon/   PicoShotd.exe: main loop, keyboard hook and RegisterHotKey, tray, Run key
src/app/      PicoShot.exe
res/          manifests, version resource, settings.default.ini
tests/        unit tests (common) and the daemon smoke test (PowerShell)
spikes/       Phase 0 measurement programs, not shipped
```

| File | Role |
|---|---|
| `src/common/ini.*` | INI document that edits the file text in place, so comments and unknown keys survive |
| `src/common/settings.*` | Typed settings, defaults, validation. The only place that knows key names |
| `src/common/hotkey_spec.*` | `"Win+Shift+S"` to modifiers and virtual key, and back |
| `src/common/paths.*` | Known folders (`SHGetKnownFolderPath`), settings path, `%PICTURES%` expansion |
| `src/common/log.*` | Optional log file, opened per line |
| `src/common/protocol.h` | Window class, message name, command numbers, status bits, error codes |
| `src/daemon/main.cpp` | State, settings apply, spawn, commands, tray menu actions |
| `src/daemon/hotkey.*` | The two ways to arm the hotkey |
| `src/daemon/tray.*` | Tray icon, balloons, on-demand menu |
| `src/daemon/startup.*` | `HKCU\...\Run` value |

Phase 2 adds `src/core/` (capture backends behind `ICaptureBackend`, image buffer, WIC export, clipboard, file names) and Phase 4 adds `src/tools/` (one file per annotation tool behind `ITool`).

## PicoShotd.exe

### Rules

- One thread. It blocks in `GetMessageW`. No timers, no polling, no worker threads, no network.
- C-style C++: no STL containers, no exceptions, no RTTI, static CRT, size-optimized.
- No Direct2D, DirectWrite, WIC or GDI+. The tray menu is built when opened and destroyed after.
- Folders and files open through `explorer.exe "<path>"` in a new process. `ShellExecute` would load the shell's COM handlers into the daemon for good.
- The working set is trimmed after startup and after each tray menu use.
- Runs as the normal user. The manifest asks for `asInvoker`.

Windows itself starts up to 3 thread-pool workers in the process during startup (loader and shell calls). They exit after about 30 seconds without work. PicoShot creates no threads.

### Startup

1. Parse `--quit` and `--settings <path>`.
2. Resolve paths. Failure shows a message box and exits.
3. Take the `Local\PicoShotDaemon` mutex. If another daemon holds it, send it command 100 (it shows "already running") and exit.
4. Create the hidden window `PicoShotDaemonWindow`. It is a top-level window, because message-only windows miss the `TaskbarCreated` broadcast and `FindWindow` cannot see them.
5. Add the tray icon.
6. Load and apply settings (below).
7. Trim the working set, enter the message loop.

### Load and apply

Runs at startup and on RELOAD.

1. If settings.ini is missing, create it from the `settings.default.ini` embedded in the exe.
2. Read and validate it. Invalid values fall back to defaults. Problems show one notification and set an error code.
3. Add or remove the Run entry.
4. Arm the hotkey if `enabled` is true.
5. Update the tray icon and tooltip.

### Hotkey

| Configured combo | `takeover_windows_handler` | Method |
|---|---|---|
| Win+Shift+S | true | `WH_KEYBOARD_LL` hook on the daemon thread |
| Win+Shift+S | false | `RegisterHotKey`, which fails because Explorer owns the combo (error 1, warning shown) |
| Anything else | either | `RegisterHotKey` |

The hook tracks left and right Win, Shift, Ctrl and Alt itself. When the trigger key goes down with exactly the configured modifiers, it swallows that key down and its key up, and posts `WM_PICOSHOT_TRIGGER` to the daemon window. Before Win or Alt goes up after a swallowed combo, it injects VK 0xE8 (unassigned), tagged in `dwExtraInfo`, so Windows does not open Start or the menu bar. The callback never allocates, waits or does I/O, because Windows drops a hook slower than `LowLevelHooksTimeout`.

Known limits: a normal-user hook does not see keys while an elevated window has focus, and Windows can remove the hook after repeated timeouts. Restart fixes the second case.

### Capture spawn

On a trigger, with `enabled` true:

1. If the `Local\PicoShotCapture` mutex exists, a capture is open: ignore the press.
2. Stamp `QueryPerformanceCounter`.
3. `CreateProcessW("<exe dir>\PicoShot.exe --capture --t0 <stamp>")`, plus `--settings` when overridden.
4. `AllowSetForegroundWindow` for the new process, close both handles.

PicoShot.exe takes the same mutex at start and exits at once if it is held, which covers a race between two presses.

### Commands

See `INTEGRATION.md`. The handler runs on the daemon thread inside `SendMessage`, so commands and hotkey presses never run at the same time.

### Errors the user sees

| Situation | Visible as |
|---|---|
| Hotkey taken | Warning notification, warning tray icon, tooltip "unavailable", error 1 |
| Hook failed | Error notification, error 2 |
| settings.ini unreadable, invalid, newer | Warning notification naming the first invalid key, error 3, 4 or 5 |
| settings.ini cannot be written | Warning notification, error 6 |
| Run entry cannot be changed | Warning notification, error 7 |
| PicoShot.exe missing | Error notification, error 8 |
| Settings folder cannot be resolved | Message box at start, exit code 1 |

Notifications are tray balloons, which Windows 10 and 11 show as toasts. If Explorer is not running yet at startup, the balloon is lost, but the tray state and GET_STATUS still report the problem once the icon appears.

### Explorer restart

Explorer broadcasts `TaskbarCreated`. The daemon adds its icon again with the current state. The keyboard hook belongs to the daemon thread, so it survives.

## PicoShot.exe

Phase 1 placeholder: takes the capture mutex, reads settings, logs the spawn latency, shows a message box, exits. The Phase 2 startup order is in PLAN.md section 3.2: DPI awareness, read settings, grab every monitor with GDI, build the window list, then load Direct2D and create one overlay per monitor.

## Settings file sharing

Three writers can touch settings.ini: the user in a text editor, Toolkit, and the daemon (only `[general] enabled`). All writers follow the same rules: change only the affected lines, keep everything else, replace the file in one step through a `.tmp` file. Readers never see a half-written file. Two writers at the same moment can still lose one change; the window is milliseconds and both writers act only on a user click.
