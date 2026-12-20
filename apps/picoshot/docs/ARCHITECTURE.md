# Architecture

PicoShot is two executables and one settings file. The split keeps idle cost near zero: the resident process is tiny, and the process that holds screen frames exits after every capture, which returns all its memory to Windows.

```
PicoShotd.exe   resident listener: hotkey, tray icon, commands, start-with-Windows
PicoShot.exe    capture process: freeze, overlay, annotate, copy and save, then exit
%APPDATA%\PicoShot\settings.ini   shared by both, and by Toolkit
```

Status: Phase 5 is built, not yet fully tested (see TESTING.md). PicoShot.exe freezes the screen, offers Region, Window and Fullscreen modes, annotates with pen, rectangle, arrow, text and blur, crops with handles, copies, saves, offers Save As, and can show a toast and play a sound. Both exes carry the PicoShot icon (`res/PicoShot.ico`, built by `res/icon/make_icon.py`).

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
| `src/daemon/settings_menu.cpp` | Tray Settings submenu: a table of 32 settings with fixed values, shown as check marks and radio lists |
| `src/daemon/hotkey.*` | The two ways to arm the hotkey |
| `src/daemon/tray.*` | Tray icon, balloons, on-demand menu |
| `src/daemon/startup.*` | `HKCU\...\Run` value |
| `src/core/capture.*` | `ICaptureBackend`, the GDI backend, monitor order, crop across monitors |
| `src/core/export.*` | WIC encoding (PNG, JPG, BMP), clipboard (`PNG` + `CF_DIBV5`), never-overwrite save |
| `src/core/filename.*` | `filename_pattern` tokens |
| `src/core/winlist.*` | Top-level window list for window mode |
| `src/app/modebar.*` | Mode bar and Fullscreen dropdown: layout, hit test, drawing |
| `src/app/toolbar.*` | Annotation toolbar: placement, hit test, icons, tooltips |
| `src/tools/canvas.*` | Anti-aliased coverage drawing into 32-bit pixels: segments, discs, convex polygons, rectangles |
| `src/tools/tool.h`, `shape.cpp` | `Shape` (one annotation as vectors) and the `ITool` interface |
| `src/tools/pen.cpp`, `rect.cpp`, `arrow.cpp`, `text.cpp` | One file per tool |
| `src/tools/registry.cpp` | The tool list in toolbar order; a new tool is one file plus one line here |
| `src/tools/doc.*` | The shapes in drawing order and the undo history |
| `src/tools/render.*` | Draws the shapes into the exported image |
| `src/app/main.cpp` | Capture process startup order, export decisions, error notifications |
| `src/app/overlay.*` | One overlay window per monitor, selection, painting |

`src/tools/` builds as its own library (`picoshot_tools`), so the unit tests use the same canvas, tools and history as PicoShot.exe.

## PicoShotd.exe

### Rules

- One thread. It blocks in `GetMessageW`. No timers, no polling, no worker threads, no network.
- C-style C++: no STL containers, no exceptions, no RTTI, static CRT, size-optimized.
- No Direct2D, DirectWrite, WIC or GDI+. The tray menu is built when opened and destroyed after.
- Folders and files open through `explorer.exe "<path>"` in a new process. `ShellExecute` would load the shell's COM handlers into the daemon for good.
- The working set is trimmed after startup and after each tray menu use.
- Tray menu, Settings: `Open settings.ini`, then one submenu per section. Current values come from the user's file, else from the embedded defaults. A pick writes that one key with `IniSet` (comments and other lines kept) and reloads like RELOAD. A value set by hand that is not in the list shows as checked and greyed. `Change save folder...` opens a folder picker (COM is started only for it). Palette, font, file name pattern and widths stay file-only. The menu follows `[ui] theme`: dark uses the undocumented uxtheme.dll ordinals 135 (SetPreferredAppMode) and 136 (FlushMenuThemes), the only way to get dark Win32 popup menus. No custom background brush: Windows draws the border in its own grey, so a black brush gave a two-tone menu. Without those exports the menu stays light.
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
4. `AllowSetForegroundWindow` for the new process. Keep the process handle; the message loop (`MsgWaitForMultipleObjectsEx`) wakes when it ends. An exit code from 0xC0000000 to 0xCFFFFFFF is a crash: error notification, error 9. A newer capture replaces the watched handle.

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
| PicoShot.exe crashed | Error notification "PicoShot closed unexpectedly (error 0x...)", error 9 |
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
4. Draw the border (two 1 px lines just outside the selection, so no captured pixel is covered).
5. Draw the annotations clipped to the selection, the text caret, the Select decoration and the 8 selection handles.
6. Draw the size readout, the mode bar and the toolbar.
7. Blit the band to the window.

Only the area that changed is invalidated: the XOR of the old and new selection, both borders (or handle rings), both readout boxes, the bar or toolbar when they changed, and the bounds of changed shapes. A pen stroke repaints only its newest segment. No second full-size bitmap exists.

Direct2D was tried first and dropped (PERF.md, Phase 2). Hardware render targets load the GPU driver: the overlay showed about 140 ms later and the process committed about 126,000 KB more. Software render targets committed about 110,000 KB more.

### Anti-aliased drawing

Annotations and the toolbar draw through `tools/canvas`, a small coverage rasterizer. No GDI+, Direct2D or other DLL is loaded for it.

- A shape is first built as an 8-bit coverage mask, one band in size, then blended once in its color. Where segments of one stroke overlap, the mask keeps the maximum, so a stroke has no darker joints.
- Coverage comes from the distance of each pixel center to the shape edge: `clamp(halfWidth + 0.5 - distance)` for segments and discs, the largest edge distance for convex polygons, a rounded-box distance for rounded rectangles. Axis-aligned rectangle strokes use exact pixel area.
- Text uses GDI `DrawTextW` with grayscale anti-aliasing (`ANTIALIASED_QUALITY`) on the same DIB. GDI clears the alpha byte of the pixels it touches; export sets alpha to 255 again.
- The same `ITool::Draw` code runs on screen and at export, so the file matches what was on screen. Export renders in bands of 256 rows; its extra memory is one band and one mask.

### Annotation

- A `Shape` stores the tool, color, width, font size and points in virtual-screen pixels: the pen path, two rectangle corners, arrow tail and head, the text anchor and text.
- Shapes do not belong to the selection. They stay when the selection changes and are shown and exported clipped to it, so resizing the selection is the crop, and a crop that grows shows strokes that were drawn past the old edge.
- Widths and the font size are pixels at 100% scaling, multiplied by the scale of the monitor where the shape starts. A 4 px step is 5 px on a 125% monitor.
- The pen smooths its path at the release: two passes of a 1-2-1 average over the inner points. The arrow head length is `3 × width + 8` pixels.
- `Doc` keeps the shapes and the history. Every change is an add, a delete, or a modify with copies of the shape before and after. A new change drops the redo entries. Selection resizes are not in the history.
- Blur (key U) pixelates or blurs a dragged rectangle (`blur_mode`, `blur_strength` scaled by the monitor DPI like widths). It reads the captured screen through a `PixelSource` with the annotations drawn before it rendered in (`DrawShapes` in `tools/render`), so paint, boxes, arrows and text under a blur are blurred with the screen. Annotations drawn after a blur stay sharp over it. It reads only inside the selection, so the overlay (frames) and the export (a copy of the crop under blur shapes) compute the same pixels. Pixelate blocks align to the shape's own corner. Blur is three box passes of radius strength / 2 each way. Results are cached (8 entries) because the overlay repaints the same shape often. The cache key includes a 64-bit hash of the shapes under the blur, so editing them recomputes it. The cache is freed before the export.
- A selection resize repaints every blur shape, because its readable area changed. Any repaint area that touches a blur grows to the whole blur, because the effect spreads a change under it past that change's edges.

### Toolbar

One rounded row: Select, Pen, Rectangle, Arrow, Text | the palette dots, the custom color swatch, thickness | Undo, Redo | Save, Finish, Cancel. The selected tool has a blue background, Finish a green one. Hovering an item shows its name and key above the toolbar. In the dark theme the toolbar, the mode bar, the tooltips and the size readout are black (#000000) with a #3A3A3E edge. With `[ui] bar_style=blur` (default) the toolbar, its popovers and the mode bar are frosted instead: the frozen screen under them plus a 40 px margin (scaled), blurred with the blur tool's effect code (radius 20, three passes), drawn inside the edge, then tinted black at alpha 165 (light theme: #F7F7F8 at 200). It reads the frames, never the annotations, and is cached like the blur tool, so a still bar costs only the blend. Out of memory falls back to the solid color. Windows' own Mica Alt cannot be used: it applies to whole windows and samples the wallpaper, and each overlay window covers a monitor.

Two buttons open a popover on the side of the toolbar away from the selection (the other side when the monitor has no room):

- The custom swatch (a ring of 12 hues around the custom color) selects the custom color and opens a picker: a 150 x 150 px saturation and brightness square, a hue strip, and the color as a swatch plus `#RRGGBB`. The square and strip are written pixel by pixel through the canvas at each paint. Dragging restyles the picked shape live and records one undo step at the release.
- Thickness opens a slider from 1 to 64 px with the value as text. The slider is quadratic (width = 1 + 63 t²), so the thin end has the finer steps.

A click outside the popover or Esc closes it; that click does nothing else. Any toolbar button also closes it. The custom color is saved to `state.ini` `[annotation] custom_color` at exit, so it carries to the next capture.

The text format bar is a second rounded row on the far side of the toolbar from the selection (the near side when the far side has no room). It shows with the Text tool, while text is typed, and when the Select tool has picked a text. Its items: font family (the current name and a chevron), font size, then Bold, Italic and Underline toggles (blue when on). Family and size open a scrolling list under the bar: the family list holds every font installed on this PC (`EnumFontFamiliesExW`, read once per capture, sorted, vertical `@` faces and repeats dropped), each name drawn in its own font except symbol fonts. The size list holds 8 to 200 px. In an open list the wheel scrolls, the scroll bar drags, typing jumps to the first name that starts with the typed letters (a 1 s pause starts over), the arrows and Page Up/Down move the pick, Enter takes it and Esc closes. A change applies to the text being typed or the picked text (one undo step) and to every new text. Clicking the format bar while typing keeps the text open. The values go to `state.ini` `[annotation] text_font`, `text_size`, `text_bold`, `text_italic`, `text_underline` at exit; `text_font` empty and a missing `text_size` mean `[annotation] font` and `font_size`.

Placement (`[ui] toolbar_position`): below the selection 10 px (scaled) away; above it when there is no room below; inside at the bottom when there is room on neither side, such as a full-screen selection. It is centered on the selection and kept on that monitor. Redo is left out when the monitor is too narrow for the whole row. The toolbar hides while the selection is drawn or resized.

### Mode bar

`Region | Window | Fullscreen | v` (each mode with a 16 px icon left of its name: corner brackets, a window with a title bar, a monitor on a stand; drawn anti-aliased on the canvas) at the top center of the monitor under the cursor, 16 px (scaled) below its top edge. It moves to another monitor when the cursor does, except while its dropdown is open. It is drawn by the overlay into the frozen image's band buffer, so it is never part of a capture. Colors follow `[ui] theme`; `system` reads `AppsUseLightTheme` from `HKCU\Software\Microsoft\Windows\CurrentVersion\Themes\Personalize`.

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
| Press outside a finished selection | Starts a new selection, as without one. Annotations stay |
| Drag a selection edge or corner | Resizes the selection: the crop. Each edge is grabbable along its whole length, 10 px outside to 5 px inside (scaled); corners reach 12 px along their edges and win over edges. A resized window or monitor selection becomes Region |
| Pen, Rectangle, Arrow: drag inside the selection | Draws the shape |
| Text: click inside the selection | Places text. Typing adds to it, Shift+Enter starts a line, Backspace deletes. Enter or a click elsewhere commits; Esc drops it |
| Select: click a shape, drag | Picks it and moves it. Rectangles have 4 corner handles, arrows 2 end handles |
| Delete or Backspace | Deletes the picked shape |
| Color dot, custom swatch, thickness slider, keys 1 to palette size + 1 (the last is the custom color), mouse wheel | Sets the color or thickness; also restyles the picked shape or the text being typed. The wheel steps 1 px up to 10, 2 px up to 20, 4 px above |
| V, P, B, A, T | Select, Pen, Rectangle, Arrow, Text |
| Ctrl+Z; Ctrl+Y or Ctrl+Shift+Z | Undo; redo |
| Ctrl+B, Ctrl+I, Ctrl+U | Bold, italic, underline, while the text format bar shows |
| Mouse wheel with text | Steps the font size through the size list, with the Text tool, while typing, over the size button, or with a text picked |
| Finish button (green check), Ctrl+C | Finish: copy, then close (Ctrl+C keeps the overlay with `close_after_copy=false`). Enter does not finish |
| Double-click on an empty spot of the selection, Select tool | Finish. With a drawing tool a double-click draws |
| Ctrl+S, Save button | Save to `folder` and copy, then close |
| Ctrl+Shift+S | Save As: the Windows file dialog over the frozen screen; a saved file is also copied. Cancel returns to the overlay. A save closes it unless `close_after_save=false` |
| Right-click | Closes the dropdown; else commits text; else unpicks; else clears the selection; else cancels |
| Esc | Closes the dropdown; else drops text being typed; else cancels. Alt+F4 cancels |
| Display change while open | Cancel, logged |

The readout shows the highlighted size in physical pixels: next to the cursor while a selection is drawn or resized, above the top left corner of a finished selection.

### Window list

`EnumWindows` order is the z-order, so the first window containing the cursor is the one on top. Skipped: hidden and minimized windows, cloaked windows (other virtual desktops, suspended Store apps), click-through windows (`WS_EX_TRANSPARENT`, used by game and GPU overlays that would otherwise cover everything), layered windows at alpha 0, and the desktop (`Progman`, `WorkerW`). Rectangles are clipped to the desktop. A window covered by another shows what was on screen: the capture is the frozen screen, not the window's own content.

### state.ini

`state.ini` next to settings.ini holds what PicoShot remembers between captures: `[capture] last_mode`, `[annotation] custom_color` (`#RRGGBB`, default `#FFFFFF`) and the text format bar (`text_font`, `text_size`, `text_bold`, `text_italic`, `text_underline`). It is written only when one of them changed. PicoShot never writes settings.ini on its own; the daemon writes only `[general] enabled` on ENABLE and DISABLE.

### Foreground

Windows lets a process take the foreground only in some cases. The daemon's keyboard hook does not make the daemon or PicoShot.exe the last input receiver, so a plain `SetForegroundWindow` fails after the hotkey (21 of 21 runs). PicoShot.exe then injects a zero-distance mouse move with `SendInput`, which makes it the last input receiver, and retries; that worked in 21 of 21 runs. Attaching to the foreground thread's input is the last fallback. Without the foreground the overlay still shows topmost, and a click on it gives it the keyboard.

### Export

| Action | Clipboard | File |
|---|---|---|
| Finish (button, Ctrl+C, double-click) | always | if `auto_save` is true or `on_confirm` has `save` |
| Save (button, Ctrl+S) | always | always, to `folder` |
| Save As (Ctrl+Shift+S) | once saved | the file chosen in the dialog; the format follows its extension (`.png`, `.jpg`, `.jpeg`, `.bmp`), else the chosen type. The dialog asks before overwriting |
| Cancel | no | no |

- Annotations are drawn into the crop before encoding (`tools/render`).
- Before the overlay hides, the window that had the foreground before the capture gets it back. Hiding the foreground window otherwise lets Windows activate the next window, which can be the taskbar for a moment (it flickered on copy).
- Save As, and Copy with `close_after_copy=false`, run while the overlay is open (`OverlayExportFn`): the crop comes from the live frames, so the peak memory is higher there. The overlay windows are disabled while the dialog is up and get the keyboard back afterwards.
- After a copy or save: `open_folder_after_save` opens Explorer with the file selected; `show_toast` shows the toast; `play_sound` plays the `SystemNotification` sound through winmm.dll, loaded only then. The process releases the capture mutex before the sound and the toast, so the next capture can start; that capture closes any toast before it grabs the screen.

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
| Out of memory while drawing annotations into the export | "Some annotations could not be drawn: out of memory." (warning). A blur that cannot get memory is drawn as a grey box, so nothing under it shows |
| Save As dialog cannot open, or its file cannot be written | "Save As could not open the file dialog" or "Screenshot not saved to <file> (error n)." The overlay stays open for another try |

## Installer

`installer/PicoShot.iss` (Inno Setup 6.3+): per-machine to Program Files, x64, Windows 10 22H2 or newer. It installs both exes and a reference `settings.default.ini`, writes the HKLM detection key (INTEGRATION.md section 1), adds a Start menu entry, and has one task, "Start PicoShot when I sign in to Windows". The daemon has two options for it: `--startup on|off` writes `start_with_windows` and exits (exit code 1 on failure, which setup shows), and `--uninstall` quits a running daemon and removes the Run value. Setup starts the daemon through `explorer.exe` so it runs unelevated. See INTEGRATION.md section 5.

## Settings file sharing

Three writers can touch settings.ini: the user in a text editor, Toolkit, and the daemon (only `[general] enabled`). All writers follow the same rules: change only the affected lines, keep everything else, replace the file in one step through a `.tmp` file. Readers never see a half-written file. Two writers at the same moment can still lose one change; the window is milliseconds and both writers act only on a user click.
