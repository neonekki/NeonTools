# Test checklist

From PLAN.md section 13, plus the daemon behaviors. Each phase ticks the rows it touches.

Marks: `[x]` passed, `[ ]` not run yet, `n/a` not relevant until a later phase. "Auto" means `tests/daemon_smoke.ps1`, `tests/capture_smoke.ps1` or `picoshot_tests.exe` checks it; "Manual" needs a person.

Machine 1: Windows 11 Pro 26H2 build 26300, RTX 3080. Phase 1: 1920x1080 + 1080x1920 portrait, both 100%. Phase 2: plus a 2560x1440 monitor at 125%, left of the primary.

## Phase 1: daemon

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| Unit tests: INI read and write, settings validation, hotkey strings (115 checks; 159 with Phase 2) | Auto | [x] | [ ] |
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
