# Architecture

PicoShot is two executables and one settings file. The split keeps idle cost near zero: the resident process is tiny, and the process that holds screen frames exits after every capture, which returns all its memory to Windows.

```
PicoShotd.exe   resident listener: hotkey, tray icon, commands, start-with-Windows
PicoShot.exe    capture process: freeze, overlay, annotate, copy and save, then exit
%APPDATA%\PicoShot\settings.ini   shared by both, and by Toolkit
```

Status: Phase 3 is built. PicoShot.exe freezes the screen, offers Region, Window and Fullscreen modes, copies and saves. Annotation (Phase 4) comes next.

## Code layout

```
src/common/   settings parser and model, paths, hotkey strings, log, protocol numbers. No UI.
src/core/     capture backends, crop, WIC encoding, clipboard, file names. No UI.
src/daemon/   PicoShotd.exe: main loop, keyboard hook and RegisterHotKey, tray, Run key
src/app/      PicoShot.exe: startup order, overlay windows, export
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
| `src/core/capture.*` | `ICaptureBackend`, the GDI backend, monitor order, crop across monitors |
| `src/core/export.*` | WIC encoding (PNG, JPG, BMP), clipboard (`PNG` + `CF_DIBV5`), never-overwrite save |
| `src/core/filename.*` | `filename_pattern` tokens |
| `src/core/winlist.*` | Top-level window list for window mode |
| `src/app/modebar.*` | Mode bar and Fullscreen dropdown: layout, hit test, drawing |
| `src/app/main.cpp` | Capture process startup order, export decisions, error notifications |
| `src/app/overlay.*` | One overlay window per monitor, selection, painting |

Phase 4 adds `src/tools/` (one file per annotation tool behind `ITool`).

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

Started by the daemon as `PicoShot.exe --capture --t0 <qpc> [--settings <path>]`. One capture per process; the process exit returns all memory.

### Startup order

1. Take the `Local\PicoShotCapture` mutex; exit if another capture holds it.
2. Read settings.ini. Invalid values use defaults silently: the daemon already reported them.
3. Grab every monitor with GDI (`BitBlt` with `CAPTUREBLT` into one DIB section per monitor), before any window exists. With `include_cursor`, the cursor is drawn into its monitor's frame.
4. Build the window list (`EnumWindows`, z-order), so the overlay is never in it.
5. Pick the start mode: `default_mode`, or with `remember_last_mode` the `last_mode` in state.ini.
6. Create one borderless topmost window per monitor, cloaked. Paint each, uncloak all, take the foreground, `DwmFlush`. The windows never show an empty frame.
7. Run the message loop until the user finishes.
8. Free the GDI objects, crop the selection out of the frames, free the frames, then encode, copy and save. Write the final mode to state.ini when it changed.

Monitors are ordered primary first, then left to right, then top to bottom. `{monitor}` and the Phase 3 Fullscreen list use this order.

### Overlay rendering

Plain GDI. Each frame stays selected in a memory DC. A paint composes only the invalid rectangles, in bands of 128 rows, in one shared band buffer:

1. Copy the frame band.
2. Dim it: `GdiAlphaBlend` of a 1x1 black bitmap at `dim_opacity`.
3. Copy the selection part again, undimmed.
4. Draw the border (two 1 px lines just outside the selection, so no captured pixel is covered) and the size readout.
5. Blit the band to the window.

During a drag only the area that changed is invalidated: the XOR of the old and new selection, both borders and both readout boxes. No second full-size bitmap exists.

Direct2D was tried first and dropped (PERF.md, Phase 2). Hardware render targets load the GPU driver: the overlay showed about 140 ms later and the process committed about 126,000 KB more. Software render targets committed about 110,000 KB more. Phase 4 needs anti-aliased strokes; that phase decides how to draw them (Direct2D on a DC render target only while annotating is the first candidate).

### Mode bar

`Region | Window | Fullscreen | v` at the top center of the monitor under the cursor, 16 px (scaled) below its top edge. It moves to another monitor when the cursor does, except while its dropdown is open. It is drawn by the overlay into the frozen image's band buffer, so it is never part of a capture. Colors follow `[ui] theme`; `system` reads `AppsUseLightTheme` from `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`.

The dropdown lists `Current monitor`, `Monitor n    W × H` for each monitor in frame order, and `All monitors`.

### Input

| Input | Result |
|---|---|
| Region mode: drag | Selects a region. It can cross monitors, also monitors with different scaling |
| Window mode: hover, click | The window under the cursor is highlighted (DWM extended frame bounds, no shadow); a click selects it |
| Fullscreen mode: hover, click | The monitor under the cursor is highlighted (all monitors with `fullscreen_default_target=all`); a click selects it |
| Fullscreen button | Selects the default target at once |
| Dropdown item | Selects that monitor, the current monitor, or all monitors |
| Drag in Window or Fullscreen mode | Switches to Region and selects the dragged rectangle |
| R, W, F | The Region, Window and Fullscreen buttons |
| Click without a drag in Region mode | Clears the selection |
| Enter, double-click inside the selection | Confirm: runs `on_confirm` |
| Ctrl+C | Copy |
| Right-click | Closes the dropdown; else clears the selection; else cancels |
| Esc | Closes the dropdown; else cancels. Alt+F4 cancels |
| Display change while open | Cancel, logged |

The readout shows the highlighted size in physical pixels. With a finished selection it adds "Enter to finish, Esc to cancel"; the Phase 4 toolbar replaces that hint.

### Window list

`EnumWindows` order is the z-order, so the first window containing the cursor is the one on top. Skipped: hidden and minimized windows, cloaked windows (other virtual desktops, suspended Store apps), click-through windows (`WS_EX_TRANSPARENT`, used by game and GPU overlays that would otherwise cover everything), layered windows at alpha 0, and the desktop (`Progman`, `WorkerW`). Rectangles are clipped to the desktop. A window covered by another shows what was on screen: the capture is the frozen screen, not the window's own content.

### state.ini

`state.ini` next to settings.ini holds what PicoShot remembers between captures: `[capture] last_mode`. It is written only when the mode changed. PicoShot never writes settings.ini on its own; the daemon writes only `[general] enabled` on ENABLE and DISABLE.

### Foreground

Windows lets a process take the foreground only in some cases. The daemon's keyboard hook does not make the daemon or PicoShot.exe the last input receiver, so a plain `SetForegroundWindow` fails after the hotkey (21 of 21 runs). PicoShot.exe then injects a zero-distance mouse move with `SendInput`, which makes it the last input receiver, and retries; that worked in 21 of 21 runs. Attaching to the foreground thread's input is the last fallback. Without the foreground the overlay still shows topmost, and a click on it gives it the keyboard.

### Export

| Action | Clipboard | File |
|---|---|---|
| Confirm | if `on_confirm` has `copy` | if `on_confirm` has `save`, or `auto_save` is true |
| Copy (Ctrl+C) | always | if `auto_save` is true |
| Cancel | no | no |

- The crop is copied out of the frames at native pixels. Areas no monitor covers are black.
- Encoding uses WIC, 24-bit output for PNG, JPG and BMP. When the file is PNG, the same bytes go to the clipboard.
- Clipboard: the registered `PNG` format and `CF_DIBV5` (32-bit, bottom-up, alpha 255). Windows derives `CF_DIB` and `CF_BITMAP`. The clipboard keeps the data after the process exits.
- Files are created with `CREATE_NEW`, so an existing file is never overwritten (see SETTINGS.md, `filename_pattern`).

### Errors the user sees

PicoShot.exe has no tray icon. It sends errors to the daemon with `WM_COPYDATA` (internal command 101), and the daemon shows them as tray notifications. Without a daemon it shows a message box.

| Situation | Message |
|---|---|
| Screen grab failed | "PicoShot could not capture the screen." |
| Overlay windows failed | "PicoShot could not open the capture overlay." |
| Save folder unresolvable, cannot be created, file write failed | "Screenshot not saved ..." with the folder and the Windows error code |
| Clipboard held by another program for 0.5 s | "Screenshot not copied: another program is holding the clipboard." |
| Out of memory for the crop | "Screenshot not copied or saved: out of memory." |

## Settings file sharing

Three writers can touch settings.ini: the user in a text editor, Toolkit, and the daemon (only `[general] enabled`). All writers follow the same rules: change only the affected lines, keep everything else, replace the file in one step through a `.tmp` file. Readers never see a half-written file. Two writers at the same moment can still lose one change; the window is milliseconds and both writers act only on a user click.
