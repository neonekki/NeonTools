# Test checklist

From PLAN.md section 13, plus the daemon behaviors. Each phase ticks the rows it touches.

Marks: `[x]` passed, `[ ]` not run yet, `n/a` not relevant until a later phase. "Auto" means `tests/daemon_smoke.ps1`, `tests/capture_smoke.ps1` or `picoshot_tests.exe` checks it; "Manual" needs a person.

Machine 1: Windows 11 Pro 26H2 build 26300, RTX 3080. Phase 1: 1920x1080 + 1080x1920 portrait, both 100%. Phase 2: plus a 2560x1440 monitor at 125%, left of the primary.

## Phase 1: daemon

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| Unit tests: INI read and write, settings validation, hotkey strings (115 checks; 159 with Phase 2; 197 with Phase 4; 212 with the picker; 225 with Phase 5) | Auto | [x] | [ ] |
| Daemon starts, window found by class, GET_STATUS flags correct | Auto | [x] | [ ] |
| GET_VERSION, reserved CAPTURE and unknown commands | Auto | [x] | [ ] |
| DISABLE writes `enabled=false`, keeps unknown keys, comments, sections and BOM | Auto | [x] | [ ] |
| Disabled: Win+Shift+S starts nothing | Auto (synthetic keys) | [x] | [ ] |
| Win+Shift+S through the hook starts PicoShot.exe | Auto (synthetic keys) | [x] | [ ] |
| Win+Shift+S with real keys starts PicoShot.exe, Start menu stays closed | Manual | [ ] | [ ] |
| Hotkey pressed again while the capture is open: nothing starts | Auto | [x] | [ ] |
| Other combo (Ctrl+Alt+Shift+F11) through RegisterHotKey | Auto | [x] | [ ] |
| Invalid hotkey: default used, warning, error 4 | Auto | [x] | [ ] |
| Win+Shift+S with takeover off: error 1, warning icon | Auto | [x] | [ ] |
| Corrupt (non-UTF-8) settings.ini: defaults, error 3 | Auto | [x] | [ ] |
| Missing settings.ini: recreated from defaults | Auto | [x] | [ ] |
| Empty settings.ini: all defaults | Auto (unit) | [x] | [ ] |
| Second PicoShotd.exe exits, "already running" notification | Auto (exit), Manual (notification) | [x] / [ ] | [ ] |
| Explorer restart: tray icon returns, hook still active | Auto | [x] | [ ] |
| `--quit` stops the daemon, nothing left running | Auto | [x] | [ ] |
| `start_with_windows=false` leaves the Run key alone, `true` adds it | Auto (false), Manual (true) | [x] / [ ] | [ ] |
| Idle: 1 thread, 0 ms CPU | Auto (60 s), 10 min run in PERF.md | [x] | [ ] |
| Tray menu: Enabled toggle, Open settings.ini, Open save folder, Restart, Quit | Manual | [ ] | [ ] |
| Tray tooltip and warning icon match the state | Manual | [ ] | [ ] |
| Notifications appear for each error | Manual | [ ] | [ ] |
| Win+Shift+S with an elevated window in front | Manual | [ ] | [ ] |
| Win+Shift+S after the daemon quits: Windows' own handler works again | Manual (needs Snipping Tool installed) | [ ] | [ ] |
| Sign out and in with start_with_windows=true: daemon starts | Manual | [ ] | [ ] |

## Phase 2: capture core

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| Unit tests: file name tokens, crop across monitors with a gap, PNG/JPG/BMP encode and decode, never-overwrite save, `{n}` | Auto | [x] | [ ] |
| Hotkey shows the frozen overlay with keyboard focus | Auto | [x] | [ ] |
| Drag + Enter: clipboard PNG and DIB, saved PNG, pixel-exact against a test pattern | Auto | [x] | [ ] |
| Default file name `PicoShot_yyyy-MM-dd_HH-mm-ss.png` in the save folder | Auto | [x] | [ ] |
| Esc: nothing copied, nothing saved | Auto | [x] | [ ] |
| Right-click clears the selection, a second right-click cancels | Auto | [x] | [ ] |
| Click without a drag selects nothing | Auto | [x] | [ ] |
| Ctrl+C with a reverse (up-left) drag, `auto_save=false` | Auto | [x] | [ ] |
| JPG, `{n}`, `{mode}`, `{monitor}`, date subfolder, `on_confirm=save` | Auto | [x] | [ ] |
| Save folder cannot be created: error notification, still copied | Auto (log), Manual (notification look) | [x] / [ ] | [ ] |
| Selection across two monitors | Auto | [x] | [ ] |
| Pixel-exact copy on every monitor, 100% and 125% | Auto | [x] | [ ] |
| Hotkey to visible overlay under 150 ms | Auto (log): 91 to 100 ms | [x] | [ ] |
| Paste into Discord, a browser, Paint, Word | Manual | [ ] | [ ] |
| Overlay look: dim, border, readout at 100% and 125% | Manual | [ ] | [ ] |
| Drag feels smooth on the 2560x1440 monitor | Manual | [ ] | [ ] |
| `include_cursor=true` draws the cursor | Manual | [ ] | [ ] |
| Save folder on OneDrive Pictures (default `%PICTURES%`) | Manual | [ ] | [ ] |

## Phase 3: modes

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| W key, click a window, Enter: exactly the window, pixel-exact, `{mode}` = window | Auto | [x] | [ ] |
| Window button on the bar, click, Ctrl+C | Auto | [x] | [ ] |
| Drag in Window mode selects a region, ends in Region mode | Auto | [x] | [ ] |
| F key: monitor under the cursor | Auto | [x] | [ ] |
| Fullscreen button with `fullscreen_default_target=all`: whole virtual screen | Auto | [x] | [ ] |
| Dropdown: each Monitor n (3 monitors, one at 125%), All monitors | Auto | [x] | [ ] |
| Esc closes the dropdown only, second Esc cancels | Auto | [x] | [ ] |
| `remember_last_mode` through state.ini, `default_mode` | Auto | [x] | [ ] |
| Bar follows the cursor to another monitor, scaled at 125% | Manual | [ ] | [ ] |
| Window hover: shadows excluded, maximized window, window partly off screen | Manual | [ ] | [ ] |
| Dark and light theme, `theme=system` follows Windows | Manual | [ ] | [ ] |
| Mode bar never appears in a saved image | Auto (pixel checks use areas away from the bar), Manual | [x] / [ ] | [ ] |

## Phase 4: annotation

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| Pen in palette color 2 (key 2): stroke center exact color, 10 px away unchanged | Auto | [x] | [ ] |
| Rectangle is an outline in color 1; Ctrl+Z removes the last shape only; Ctrl+Y redoes | Auto | [x] | [ ] |
| Select tool: move a rectangle by its edge; click and Delete | Auto | [x] | [ ] |
| Selection handles crop (bottom right, top left), pixel-exact | Auto | [x] | [ ] |
| A stroke past the edge appears when the crop grows over it | Auto | [x] | [ ] |
| Text: click, type, Enter commits; Esc drops it and keeps the overlay | Auto | [x] | [ ] |
| Toolbar Copy, Save (file only), Cancel; Ctrl+S | Auto | [x] | [ ] |
| Custom swatch opens the picker; hue 0 plus the top-right corner draws #FF0000; Esc closes only the popover; state.ini keeps the color; key 4 draws it in the next capture | Auto | [x] | [ ] |
| Thickness slider at its right end draws a 64 px stroke | Auto | [x] | [ ] |
| HSV conversion round trip, `#RRGGBB` parsing, 3-color default palette | Unit tests | [x] | [ ] |
| Picker look, black bars, popover placement above the toolbar near a monitor's bottom edge | Manual | [ ] | [ ] |
| Canvas coverage, clip, mask cleanup; undo history order; export render across bands | Unit tests | [x] | [ ] |
| Toolbar look in dark and light theme, tooltips, full-screen selection (toolbar inside) | Manual | [ ] | [ ] |
| Drawing feel with a real mouse and pen tablet; text with a real keyboard and IME | Manual | [ ] | [ ] |
| Annotations on a 125% monitor: widths and text scaled | Manual | [ ] | [ ] |

## Phase 5: finishing

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| Save button opens Save As over the overlay; typed path saved, 400x300, closes; state.ini keeps the folder | Auto | [x] | [ ] |
| Ctrl+S, cancel: overlay stays, nothing written, Esc still closes | Auto | [x] | [ ] |
| `close_after_save=false`: `.jpg` name writes JPEG, overlay stays | Auto | [x] | [ ] |
| Blur: 12 px blocks of one color, pixels outside unchanged | Auto | [x] | [ ] |
| `close_after_copy=false`: copied, overlay stays, Esc closes | Auto | [x] | [ ] |
| Toast after Enter keeps the process; the next capture closes it first | Auto | [x] | [ ] |
| Effect math: pixelate averages and grid offset, blur keeps flat images flat, cache hits | Unit tests | [x] | [ ] |
| Daemon suite with the new message loop and crash watch | Auto | [ ] 33 of 34; idle CPU check failed during a game, rerun idle | [ ] |
| Crash notification (kill PicoShot.exe with an access violation) | Manual | [ ] | [ ] |
| Toast look, click opens folder, hover keeps it; `play_sound`; `open_folder_after_save` | Manual | [ ] | [ ] |
| Icon in Explorer, Task Manager, tray at 100%, 125%, 150% | Manual | [ ] | [ ] |
| Taskbar shows above the overlay while Save As is open (known, cosmetic) | Manual | [ ] | [ ] |

## Phase 6: ship

Inno Setup 6.7.3 (per user, winget) builds the setup on machine 1. The rest is manual.

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| `installer\build_installer.cmd` writes `PicoShot-0.1.0-setup.exe` (2,363,362 B) | Auto | [x] | [ ] |
| Install: files in Program Files, HKLM key with InstallPath, Version, SchemaVersion; daemon runs unelevated (Task Manager, Elevated column) | Manual | [ ] | [ ] |
| "Start with Windows" ticked and unticked: `start_with_windows` and the Run value follow | Manual | [ ] | [ ] |
| Update over a running daemon: no "file in use" prompt, settings kept | Manual | [ ] | [ ] |
| `/VERYSILENT /SUPPRESSMSGBOXES /NORESTART` install and uninstall | Manual | [ ] | [ ] |
| Uninstall: daemon gone, Run value gone, HKLM key gone; settings kept unless chosen or `/REMOVEUSERDATA` | Manual | [ ] | [ ] |
| Frosted bars (`bar_style=blur`) look right in dark and light; `solid` gives the old look | Manual | [ ] | [ ] |
| Palette dots are red, green, white | Manual | [ ] | [ ] |

## Finish and Save rework (2026-12-18)

`tests/capture_smoke.ps1` still drives the old behaviour (Enter confirms, Copy button, Save opens Save As, auto-save on) and needs updating before its next run. The user asked to skip test runs for now.

## PLAN.md section 13 matrix

| Row | Phase 1 | Later |
|---|---|---|
| Windows 10 22H2 and Windows 11 (latest) | Windows 11 26H2 only | Run all phases on both |
| One monitor, two monitors, mixed DPI, monitor left of or above the primary | Phases 2 and 3: 3 monitors, one at 125% left of the primary, one 351 px above its top: [x]. One monitor: [ ] | |
| Taskbar on each edge and auto-hide | n/a | Phase 2: [ ] not run yet |
| Foreground app elevated | [ ] hotkey row above | Phase 2 overlay: [ ] not run yet |
| Borderless and exclusive fullscreen game | n/a | Phase 2: [ ] not run yet |
| HDR on | n/a | Phase 2: [ ] not run yet |
| Hotkey pressed twice quickly, hotkey while overlay open | [x] Phase 1 placeholder, [x] Phase 2 overlay (daemon smoke) | |
| Explorer restart (tray icon returns) | [x] | |
| Save folder missing, read-only, on OneDrive | Open save folder creates it: [ ] manual | Phase 2 and 5 |
| Clipboard paste into Discord, a browser, Paint, Word | [ ] manual row above | |
| Settings: missing, empty, invalid values, unknown keys preserved | [x] | |
| Install, silent update over a running daemon, uninstall, Run key cleanup | n/a | Phase 6 |
| Win+Shift+S with an elevated window, and after the daemon quits | [ ] manual rows above | |
