# PicoShot: Plan and Specification

Status: Phase 0 (spikes) through Phase 4 (annotation) are done. Phase 5 (finishing) and Phase 6 (installer, docs) are built and await manual testing. See docs/PHASE0.md and docs/PERF.md. This file is the authoritative spec. If anything in the Opus prompt disagrees with this file, this file wins unless the prompt says otherwise.

Authors: neonekki and kwanteks. Repo: Synergy-Tweaks/PicoShot. Companion app: Toolkit (WinUI 3 / C#), integration comes later but must be possible without redesign.

---

## 1. What PicoShot is

A lightweight Windows screenshot tool that replaces the Win+Shift+S snip. Press the hotkey, the screen freezes and darkens, you select what to capture, a small toolbar appears on that same frozen screen, you annotate and copy or save.

The defining goal is the lowest possible idle RAM and CPU. The app only costs real memory for the few seconds a capture is open, and all of it goes back to Windows the instant the capture ends.

### Goals

1. Idle cost as close to zero as possible: no polling, no timers, no worker threads, no network.
2. Fast: hotkey to frozen overlay on screen in about 150 ms or less on a 1080p monitor. Friend's complaint about the built-in tool is delay, so speed is a feature.
3. Replaces Win+Shift+S on Windows 10 and Windows 11.
4. Modes: drag region, window, fullscreen (with a monitor dropdown including all monitors).
5. Annotation: freehand pen, rectangle, arrow, text, blur/pixelate, with colors, plus select/move/delete, undo/redo, crop by adjusting the selection.
6. Output: copy to clipboard, auto-save to Pictures\PicoShot, manual Save As.
7. Deep, documented settings with reasonable defaults, in a plain settings.ini.
8. Fully standalone, but controllable by Toolkit through a small documented contract.

### Non-goals for v1 (deferred, keep the code open for them)

Screen recording or GIF, scrolling capture, OCR, delay timer, extra hotkeys (PrtSc and similar), ellipse, highlighter, numbered step markers, freeform lasso selection, runtime DLL plugins, a PicoShot-owned settings window, built-in auto-update, cloud upload, ARM64 builds.

---

## 2. Decisions log (from the interview)

| Topic | Decision |
|---|---|
| Language and UI | C++ with Win32, static CRT, no frameworks, no .NET, no Qt, no WinUI. The overlay draws with GDI (Phase 2 measurement: Direct2D added about 140 ms and 110 to 126 MB). Annotations use an own coverage rasterizer (Phase 4, ARCHITECTURE.md) |
| Background model | Tiny resident listener plus a separate capture process that exits after each capture |
| RAM targets | Idle: lowest possible, measured every build. Active: 20 to 40 MB is acceptable, must be fully released right after |
| Platforms | Windows 10 22H2 (build 19045) and Windows 11, x64, with an installer. Older Windows 10 builds are unsupported |
| Installer | Setup only, no portable build (matches Toolkit). Installed to Program Files |
| Hotkey takeover | Low-level keyboard hook (WH_KEYBOARD_LL) in the daemon swallows Win+Shift+S. Changed 2026-12-17: the registry route failed the Phase 0 spike. RegisterHotKey for any other hotkey |
| Hotkeys | One main hotkey, default Win+Shift+S. No extras |
| Capture modes | Drag region, window, fullscreen with dropdown (current monitor, each monitor, all monitors) |
| Capture UX | Screen freezes and darkens on hotkey, top mode bar, selection, annotation toolbar appears on the frozen screen. There is no separate editor window |
| Annotation | Pen (freehand), rectangle, arrow, text, blur/pixelate, color choice, select/move/delete, undo/redo, crop via selection handles |
| Saving | Auto-save every shot to Pictures\PicoShot, plus manual Save As |
| Settings depth | Deepest options for Saving and After-capture workflow. Everything else has fewer, sensible options |
| Settings UI | No PicoShot settings window in v1. Tray menu toggles, hand-editable settings.ini, and a Toolkit tab. A frontend can be added later |
| Toolkit control | Edit all settings, enable/disable/restart/quit PicoShot, install/update/uninstall. Triggering a capture from the toolkit is not required |
| Updates | No network code in PicoShot. Toolkit or GitHub Releases deliver updates |
| License | Undecided. Ask again before the first release. Until then use only permissively licensed dependencies (MIT, BSD, zlib, Apache-2.0), no GPL code |
| Releases | The Synergy team owns the installer and the GitHub Releases. Details decided later |
| Fullscreen flow | Fullscreen shows the annotation toolbar, same as the other modes |
| Copy | Copy closes the capture by default (`close_after_copy=true`) |
| Modularity | Mainly means flexible settings with good defaults. Internally keep a small clean separation, without a plugin system |

Reference image: the user shared a photo of an existing tool with a dimmed frozen screen, a bright selection with a thin border, and a rounded toolbar below it holding: pen, box, arrow, text, six color dots, a thickness dot, undo, save, copy, confirm, close. It is a functional reference only. PicoShot must use its own visual design, do not copy its look.

---

## 3. Architecture

Two executables, one settings file.

```
PicoShotd.exe   resident listener (always running, tiny)
PicoShot.exe    capture + overlay + annotation (starts on hotkey, exits when done)
settings.ini   per-user, shared contract with Toolkit
```

### 3.1 PicoShotd.exe (resident)

- Plain Win32, written in C-style C++: no STL containers in the hot path, no iostream, no exceptions, no RTTI, static CRT (/MT), size optimized.
- One hidden top-level window (not message-only, because message-only windows do not receive the TaskbarCreated broadcast needed to re-add the tray icon after Explorer restarts). Class name: `PicoShotDaemonWindow`.
- Responsibilities: Win+Shift+S keyboard hook or RegisterHotKey (section 8), tray icon with small menu (Enabled toggle, Open settings.ini, Open save folder, Restart, Quit), receive commands from Toolkit, apply start-with-Windows (HKCU Run key), spawn the capture process.
- Blocks in GetMessage. No threads, no timers, no polling, no network. Idle CPU should read 0.00%.
- Loads no Direct2D, no WIC, no DirectWrite, no GDI+. Tray menu is created on demand and destroyed after use.
- After startup, trim the working set once (SetProcessWorkingSetSize with -1, -1).
- Runs as the normal user, never elevated.
- On hotkey: CreateProcessW for `PicoShot.exe --capture` from its own folder, close the handles immediately.
- Idle memory target: as low as it goes. Expect a few MB. Record the real private working set for every build in docs/PERF.md and treat regressions as bugs.

### 3.2 PicoShot.exe (capture process)

- Single instance per user through a named mutex (`Local\PicoShotCapture`). A second hotkey press while one is open is ignored.
- Startup order matters for speed and for the frozen-frame feel:
  1. Do as little as possible: set DPI awareness (per-monitor v2, also in the manifest), read settings.ini.
  2. Snapshot all monitors immediately, before any window is created.
  3. Build the window list (for window mode) before the overlay exists, so the overlay is never in the list.
  4. Only then create the overlay (GDI, cloaked until painted). WIC is delay-loaded and maps only at export.
- Exits when the capture is confirmed, copied, saved or cancelled. Process exit is what frees memory. Do not try to "clean up and stay alive".
- If the toast setting is on, the process may stay alive briefly (about 1.5 s) to show it, after releasing the frame bitmaps.

### 3.3 Internal code layout (small and clean, no plugin system)

```
src/
  common/      settings parser, paths, strings, logging (off by default)
  core/        capture backends, image buffer, export (WIC), clipboard, filename patterns
  daemon/      PicoShotd main, tray, hotkey, command receiver
  app/         PicoShot main, overlay windows, mode bar, selection, toolbar, rendering
  tools/       one file per annotation tool, all implementing ITool
installer/     Inno Setup script
docs/          PLAN.md, ARCHITECTURE.md, SETTINGS.md, INTEGRATION.md, BUILD.md, PERF.md
```

Rules that keep it modular:

- `core` has no UI code, so a future tool (or Toolkit) can reuse it.
- Every annotation tool implements one `ITool` interface (pointer down/move/up, draw, hit-test, serialize to an object). Adding ellipse or highlighter later means adding one file and one line in a registry. No other file changes.
- Capture backends implement `ICaptureBackend`. v1 ships GDI. DXGI Desktop Duplication can be added without touching the overlay.
- No runtime plugins, no build-time feature matrix in v1.

### 3.4 Toolchain

MSVC (Visual Studio 2022 Build Tools), C++20, CMake. Flags: static CRT (/MT), /O1 or /Os, /GL with /LTCG, /OPT:REF and /OPT:ICF, no exceptions and no RTTI in the daemon. x64 only. Windows SDK for GDI, WIC, DWM (Direct2D only if Phase 4 needs it for annotation). No third-party libraries unless a spike proves one is needed (WebP is the likely first candidate, and it is deferred).

---

## 4. Capture flow

1. User presses the hotkey. The daemon receives WM_HOTKEY and spawns `PicoShot.exe --capture`.
2. The capture process grabs every monitor into memory immediately (see section 4.1). Nothing is shown yet.
3. The overlay appears: one borderless topmost window per monitor, covering the full monitor including the taskbar, showing the frozen frame darkened (default dim 50%).
4. The mode bar appears at the top center of the monitor under the cursor: `Region | Window | Fullscreen v`.
   - Region: drag to select. Live dimensions readout near the cursor. The selected area is shown undimmed.
   - Window: hovering highlights the window under the cursor (use DWMWA_EXTENDED_FRAME_BOUNDS so shadows are excluded). Click selects it.
   - Fullscreen: the button captures the default target. The dropdown lists: Current monitor (the one under the cursor), Monitor 1, Monitor 2 and so on (show number and resolution), All monitors.
   - Esc cancels from any state.
5. When a selection exists (after mouse release, after a window click, or after a fullscreen choice), the annotation toolbar appears attached to the selection: below it by default, above if there is no room, inside at the bottom for a full-screen selection. The selection stays adjustable with 8 handles until confirmed. Resizing the selection is the crop.
6. The user annotates (section 5) and finishes with one of the toolbar actions (section 5.3).
7. Export happens at native pixels (never DPI-scaled), the process exits, memory is freed.

### 4.1 Capture backend

Interface: `ICaptureBackend::GrabMonitor(monitorIndex) -> BGRA buffer + origin + dpi`.

- v1 default: GDI (BitBlt from the screen DC with CAPTUREBLT) per monitor. It has the smallest startup cost, loads no GPU stack before the grab, and works on Windows 10 and 11.
- Known GDI limits: HDR content is not tone-mapped correctly, some hardware-overlay and exclusive-fullscreen game surfaces come out black, protected content is black.
- Later backend: DXGI Desktop Duplication, used as an automatic fallback when a frame comes back fully black, or as a setting. Windows.Graphics.Capture is not planned (async WinRT, heavier, and shows a capture border on some builds).
- Phase 0 must benchmark GDI against DXGI for latency and memory on at least 1080p and 4K before this choice is final.
- The cursor is not captured by default (setting `include_cursor`).
- Mixed DPI: work in physical pixels everywhere, one overlay window per monitor, per-monitor DPI awareness v2. Mixed-DPI coordinate bugs are the most likely source of selection offsets, so test early.

### 4.2 Memory reality check

Raw frame size sets the floor: 1080p is about 8.3 MB, 1440p about 14.7 MB, 4K about 33 MB per monitor, per copy.

- Keep one frame copy per monitor. Dim the screen by drawing a translucent black rectangle over the bitmap, and draw the selection by re-drawing the bitmap clipped to the selection. Never make a second dimmed bitmap.
- Annotations are stored as vector objects until export. Blur/pixelate is computed at export (and as a cheap preview while editing).
- With a single 1080p or 1440p monitor the active peak should land inside the 20 to 40 MB budget. Multiple 4K monitors will exceed it. This is expected, and the memory is still released on exit.

---

## 5. Overlay, toolbar and annotation

### 5.1 Layout

- Mode bar: top center, small rounded bar.
- Annotation toolbar (one row, rounded, attached to the selection): tool buttons, color dots, thickness control, undo, redo (hidden if space is tight), then Save, Copy, Confirm, Cancel.
- Both bars follow the system theme (dark or light) by default and use their own styling.

### 5.2 Tools (each is one file implementing ITool)

| Tool | Behavior | Notes |
|---|---|---|
| Pen | Freehand stroke with the mouse | Smooth the path a little. Round caps |
| Rectangle | Drag to draw an outline box | `rectangle_filled` setting, default off |
| Arrow | Drag from tail to head | Head size scales with thickness |
| Text | Click to place, type, Enter or click away to commit | Font and size from settings, color from the toolbar |
| Blur / Pixelate | Drag a region | Mode and strength from settings |
| Select | Click an object to move, resize, delete | Delete key removes it |

Shared: 6 color dots (palette from settings), thickness (3 sizes, mouse wheel adjusts), Ctrl+Z undo, Ctrl+Y redo, Esc cancel, Enter confirm. Annotation objects are clipped to the selection at export.

### 5.3 Toolbar actions

| Action | Default behavior |
|---|---|
| Confirm (check, Enter) | Runs the configured `on_confirm` list, default: copy to clipboard and auto-save, then closes |
| Copy | Copies to clipboard. Closes if `close_after_copy` is true |
| Save | Opens Save As (loaded on demand). Remembers last folder |
| Cancel (X, Esc) | Discards everything and exits |

---

## 6. Export, clipboard and saving

- Encoding through WIC (already in Windows, no extra library): PNG (default), JPG, BMP. WebP is deferred because WIC support is not guaranteed on every Windows 10 machine.
- Clipboard: put both `PNG` (registered format) and `CF_DIBV5`, so Discord, browsers, Office and Paint all paste correctly. Setting `clipboard_formats` controls it.
- Default folder: `SHGetKnownFolderPath(FOLDERID_Pictures)` + `\PicoShot`. Never hardcode `C:\Users\...\Pictures`, because OneDrive can redirect it.
- Filename pattern tokens: `{yyyy} {MM} {dd} {HH} {mm} {ss} {ms} {n}` (counter) `{mode}` `{monitor}`. Default: `PicoShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}`.
- Conflict handling: append a number, never overwrite.
- Create the folder if missing, and fail loudly (toast or tray balloon) if writing fails, never silently.

---

## 7. Settings contract (`settings.ini`)

Location: `%APPDATA%\PicoShot\settings.ini` (per user). Do not put it in Program Files. Normal users cannot write there without admin, which would break the Toolkit tab. The installer ships a commented `settings.default.ini` next to the exe and creates the user file on first run.

Rules:

- UTF-8 (BOM tolerated). Own tiny parser, no dependencies.
- Every key optional. A missing or invalid value falls back to the default. Unknown keys and comments are preserved when Toolkit writes the file.
- `[meta] schema_version=1`. Bump only on breaking changes.
- The capture process reads the file at every launch, so most changes apply on the next capture with no reload. Only hotkey and startup settings need the daemon to reload.
- All keys, ranges and defaults are documented in `docs/SETTINGS.md`. This is a deliverable, not an afterthought.

Draft keys (final names decided during implementation, but keep this shape):

```ini
[meta]
schema_version=1

[general]
enabled=true
start_with_windows=true
log_level=off            ; off|error|debug

[hotkey]
capture=Win+Shift+S
takeover_windows_handler=true   ; Win+Shift+S only: keyboard hook swallows it (section 8)

[capture]
default_mode=region      ; region|window|fullscreen
remember_last_mode=true
fullscreen_default_target=current_monitor   ; current_monitor|all
dim_opacity=0.5
show_dimensions=true
include_cursor=false

[annotation]
default_tool=pen
palette=#FF3B30,#FF9500,#FFCC00,#34C759,#32ADE6,#FFFFFF
default_color_index=0
widths=2,4,8
default_width_index=1
rectangle_filled=false
font=Segoe UI
font_size=24
blur_mode=pixelate       ; pixelate|blur
blur_strength=12

[after_capture]
on_confirm=copy,save     ; any of: copy, save
close_after_copy=true
close_after_save=true
show_toast=false
toast_duration_ms=1500
play_sound=false
open_folder_after_save=false

[saving]
auto_save=true
folder=%PICTURES%\PicoShot
subfolder_by_date=false
format=png               ; png|jpg|bmp
jpeg_quality=92
filename_pattern=PicoShot_{yyyy}-{MM}-{dd}_{HH}-{mm}-{ss}
on_conflict=append_number
save_as_remember_last_folder=true

[clipboard]
formats=png,dib

[ui]
theme=system             ; system|dark|light
toolbar_position=auto    ; auto|below|above
```

Saving and After-capture are intentionally the deepest groups. Add more options there before adding any elsewhere.

---

## 8. Windows+Shift+S takeover

Decided 2026-12-17 after the Phase 0 spike (docs/PHASE0.md section 1): the daemon takes over Win+Shift+S with a low-level keyboard hook. The registry route is dropped.

Why: Explorer holds Win+Shift+S, so `RegisterHotKey` returns error 1409. On Windows 11 build 26300, setting `DisabledHotkeys` and restarting Explorer released nothing, not even the Win+E control. The hook caught the combo in 0.4 ms while Explorer still held it.

How it works:

- When `hotkey.capture` is Win+Shift+S and `takeover_windows_handler=true`, the daemon installs a `WH_KEYBOARD_LL` hook on its own message loop. No extra thread, no timer.
- The hook tracks Win, Shift, Ctrl and Alt state, and swallows the S down and S up of the combo. It posts a message to the daemon window, which spawns the capture process.
- Before the Win key goes up after a swallowed combo, the hook injects one unassigned key (VK 0xE8), tagged in `dwExtraInfo`. That stops Windows from reading the Win release as a lone tap that opens Start. The hook ignores its own tagged events.
- The callback only reads state, compares, and posts. It never allocates, never does I/O, and never waits. The daemon's message loop must never block either, because Windows skips a hook that exceeds `LowLevelHooksTimeout` (about 1 s) and removes it after repeated timeouts.
- Any other hotkey, or Win+Shift+S with `takeover_windows_handler=false`, uses `RegisterHotKey`. If that fails (error 1409), the tray icon shows a warning that names the likely cause: Windows or another screenshot tool owns the combo. The status query reports it. Never fail silently.
- Disable, Quit and uninstall leave nothing behind: unhooking restores Windows' own handler at once. PicoShot writes no Explorer registry values.

Known limits:

- Windows does not call a normal-user hook while an elevated window has focus. In that case Win+Shift+S goes to Windows' own snip. Document it, and test the "Foreground app elevated" row.
- Some antivirus tools flag keyboard hooks. PowerToys uses the same technique. Document it, and revisit code signing.
- If Windows removes the hook after timeouts, the hotkey stops working until the daemon restarts. The tray Restart item and Toolkit's restart fix it.

Fallback: a user-chosen alternative hotkey through `RegisterHotKey`, with Windows' own snip left alone.

Still to run: the spike on Windows 10 22H2 and a stable Windows 11 build, a real-keyboard check, and an elevated foreground window.

---

## 9. Performance and memory budgets

| Metric | Target | How to measure |
|---|---|---|
| Daemon idle CPU | 0.00% | Task Manager and `Get-Counter` over 10 minutes |
| Daemon idle private memory | As low as possible, record every build | `PrivateMemorySize64` and VMMap |
| Hotkey to frozen overlay visible | 150 ms or less on 1080p | Timestamps at spawn and first present, log in debug builds |
| Capture process peak (1080p to 1440p single monitor) | 20 to 40 MB | Same tools, at confirm time |
| After exit | Process gone, nothing left behind | Check Process list and temp files |
| Exe sizes | Keep small, record every build | Size in docs/PERF.md |

Speed rules: static link, no GPU stack in the capture path, delay-load WIC, grab the screen before creating any window, no startup file scans, read only settings.ini.

---

## 10. Toolkit integration contract

Build the contract now. The toolkit side (C#) is implemented later, in the toolkit repo.

### 10.1 Detection

Installer writes `HKLM\Software\Synergy\PicoShot` with `InstallPath`, `Version`, `SchemaVersion`. The toolkit checks this key to know if PicoShot is installed and which version.

### 10.2 Settings

The toolkit tab reads and writes `%APPDATA%\PicoShot\settings.ini` directly (section 7), preserving unknown keys and comments, then sends RELOAD.

### 10.3 Control channel (no threads, no pipes)

The daemon's hidden window (`PicoShotDaemonWindow`) receives commands through `WM_COPYDATA`, or a window message registered with `RegisterWindowMessage("PicoShot.Command")`. Zero idle cost, easy from C# with P/Invoke (`FindWindow`, `SendMessage`).

| Command | Meaning |
|---|---|
| RELOAD | Re-read settings, re-register the hotkey, re-apply startup |
| ENABLE / DISABLE | Write `[general] enabled` to settings.ini, arm or disarm the hotkey, update the tray state (persisting added in Phase 1, so the state survives a restart) |
| GET_STATUS | Return a bitmask: running, enabled, hotkey registered, takeover active (keyboard hook installed), plus a last-error code |
| QUIT | Clean exit. Restart is QUIT followed by launching `PicoShotd.exe` |
| (reserved) CAPTURE | Not in v1, reserve the number |
| GET_VERSION | Added in Phase 1: the running daemon's version, which can differ from the registry during an update |

Numeric values, status bits and error codes are in docs/INTEGRATION.md.

### 10.4 Install, update, uninstall

- Installer: Inno Setup, per-machine, to Program Files. Supports `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART`.
- The toolkit runs the setup elevated. The installer runs `PicoShotd.exe --quit` (sends QUIT and waits up to 5 s) before replacing files, and relaunches the daemon afterwards as the signed-in user, never elevated.
- Update equals running a newer installer over the old one. Settings in `%APPDATA%` are never touched.
- Uninstall: `unins000.exe /VERYSILENT`. It removes the Run key and leaves settings.ini and saved screenshots alone unless a "remove user data" option is chosen.
- Versioning: semantic versions. Toolkit shows a message if `SchemaVersion` is newer than it understands.

### 10.5 Tray menu stays useful without the toolkit

Enabled toggle, Open settings.ini, Open save folder, Restart, Quit, Version.

---

## 11. Installer notes

- Inno Setup script in `installer/`. One setup exe, no portable build.
- Installs `PicoShotd.exe`, `PicoShot.exe`, `settings.default.ini`, license, docs link.
- Optional task: start with Windows (writes the HKCU Run value).
- Neither the installer nor the daemon touches Explorer settings. The takeover is a keyboard hook that exists only while the daemon runs, so no restart or sign-out is ever needed.
- Code signing: not planned for v1, expect SmartScreen warnings. Document it in the README. If the project goes open source, look at free signing programs for open-source software.

---

## 12. Phases

Each phase ends with something runnable and a note in docs/PERF.md.

**Phase 0: spikes (no product code).** Answer the unknowns: Win+Shift+S takeover, GDI vs DXGI latency and memory, daemon idle footprint, mixed-DPI coordinate handling. Deliver a short findings report that can change the plan.

**Phase 1: daemon.** Tray, hotkey, spawn, settings parser, command receiver, start-with-Windows. Measure idle.

**Phase 2: capture core.** Freeze, dim, region selection, dimension readout, clipboard copy, auto-save, filename patterns. Esc cancel. Measure peak and latency.

**Phase 3: modes.** Mode bar, window mode with hover highlight, fullscreen with monitor dropdown, multi-monitor and mixed-DPI hardening.

**Phase 4: annotation.** Toolbar, pen, rectangle, arrow, text, colors, thickness, select/move/delete, undo/redo, selection handles as crop.

**Phase 5: finishing.** Blur/pixelate, Save As, toast, full settings depth for Saving and After-capture, error handling.

**Phase 6: ship.** Inno installer, silent flags, uninstall revert, docs (SETTINGS.md, INTEGRATION.md, BUILD.md), release checklist.

**Later:** Toolkit tab (in the toolkit repo), PicoShot settings window, DXGI backend, delay timer, more tools, WebP, recording.

---

## 13. Test matrix

Run the relevant rows after every phase.

- Windows 10 22H2 and Windows 11 (latest).
- One monitor, two monitors, mixed DPI (100% and 150%), monitor left of or above the primary.
- Taskbar on each edge and auto-hide.
- Foreground app elevated.
- Borderless fullscreen game, exclusive fullscreen game (expect black with GDI, check fallback).
- HDR on.
- Hotkey pressed twice quickly, hotkey while overlay is open.
- Explorer restart (tray icon returns).
- Save folder missing, read-only, on OneDrive.
- Clipboard paste into Discord, a browser, Paint, Word.
- Settings: missing file, empty file, invalid values, unknown keys preserved after a toolkit write.
- Install, silent update over a running daemon, uninstall, check Run key cleanup.
- Win+Shift+S with an elevated window in front, and after the daemon quits (Windows' own snip must work again).

---

## 14. Risks and unknowns

| Risk | Impact | Plan |
|---|---|---|
| Keyboard hook misses Win+Shift+S while an elevated window has focus | Windows snip opens in that case | Document, test the elevated row |
| Windows removes the hook after callback timeouts | Hotkey stops until restart | Never block the daemon thread, tray Restart fixes it |
| GDI capture black or wrong on HDR or some games | Bad screenshots | DXGI fallback on black frame |
| Mixed-DPI offsets | Wrong crops | Physical pixels, per-monitor overlays, test early |
| Antivirus flags the keyboard hook | Distribution | Hook only for Win+Shift+S takeover, RegisterHotKey otherwise, document, consider signing |
| Large frames on multiple 4K monitors | Peak RAM above 40 MB | Single frame copy, document the expectation |
| Unsigned installer | SmartScreen warning | Document, revisit signing |
| Elevated windows | Overlay or input quirks | Test, keep daemon non-elevated |

---

## 15. Questions

Answered on 2026-12-17:

1. Toolkit has no always-on helper. PicoShotd stays the resident process.
2. The Synergy team owns the installer and releases. Details come later.
3. License: undecided. Ask again before the first release.
4. Minimum Windows 10 build: 22H2 (build 19045).
5. Fullscreen shows the annotation toolbar, same as the other modes.
6. Copy closes the capture by default (`close_after_copy=true`).

Still open:

1. App icon: kwanteks has one. Needs an .ico with 16, 24, 32, 48 and 256 px sizes for the exe and the tray.
2. License (ask before the first release).
