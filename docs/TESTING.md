# Test checklist

From PLAN.md section 13, plus the daemon behaviors. Each phase ticks the rows it touches.

Marks: `[x]` passed, `[ ]` not run yet, `n/a` not relevant until a later phase. "Auto" means `tests/daemon_smoke.ps1` or `picoshot_tests.exe` checks it; "Manual" needs a person.

Machine 1: Windows 11 Pro 26H2 build 26300, RTX 3080, 1920x1080 + 1080x1920 portrait, both 100%.

## Phase 1: daemon

| Check | How | Machine 1 | Windows 10 22H2 |
|---|---|---|---|
| Unit tests: INI read and write, settings validation, hotkey strings (115 checks) | Auto | [x] | [ ] |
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

## PLAN.md section 13 matrix

| Row | Phase 1 | Later |
|---|---|---|
| Windows 10 22H2 and Windows 11 (latest) | Windows 11 26H2 only | Run all phases on both |
| One monitor, two monitors, mixed DPI, monitor left of or above the primary | n/a | Phase 2 and 3 |
| Taskbar on each edge and auto-hide | n/a | Phase 2 |
| Foreground app elevated | [ ] hotkey row above | Phase 2 overlay |
| Borderless and exclusive fullscreen game | n/a | Phase 2 |
| HDR on | n/a | Phase 2 |
| Hotkey pressed twice quickly, hotkey while overlay open | [x] with the placeholder | Phase 2 with the overlay |
| Explorer restart (tray icon returns) | [x] | |
| Save folder missing, read-only, on OneDrive | Open save folder creates it: [ ] manual | Phase 2 and 5 |
| Clipboard paste into Discord, a browser, Paint, Word | n/a | Phase 2 |
| Settings: missing, empty, invalid values, unknown keys preserved | [x] | |
| Install, silent update over a running daemon, uninstall, Run key cleanup | n/a | Phase 6 |
| Win+Shift+S with an elevated window, and after the daemon quits | [ ] manual rows above | |
