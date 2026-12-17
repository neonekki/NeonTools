# Phase 0 findings

Status: all five spikes ran on test machine 1. Still missing: mixed DPI (a monitor was off), Windows 10, 4K, HDR, games, and an elevated foreground window.

Spikes are small test programs in `spikes/`. They answer the unknowns in PLAN.md section 12 before product code starts. None of their code ships. Every user gets the design decisions they produce.

## Test machine 1

| Item | Value |
|---|---|
| OS | Windows 11 Pro 26H2, build 26300 |
| GPU | NVIDIA GeForce RTX 3080, driver 32.0.16.1088 |
| Monitors during the runs | DISPLAY1 1920x1080 at (0,0), 100%. DISPLAY3 1080x1920 portrait at (1920,-351), 100% |
| Monitor missing from runs | DISPLAY2 2560x1440 at (-2560,0). Windows dropped it from the desktop mid-session, probably because the monitor went to sleep |
| HDR | Off on both monitors |
| Toolchain | VS 2022 Build Tools 17.14, MSVC 19.44, SDK 10.0.22621, CMake 3.31, Ninja |

One machine is one data point. Windows 10, 4K, HDR, laptops and mixed DPI need runs on other machines (see "Runs still needed").

## 1. Win+Shift+S takeover

Plan A (registry + RegisterHotKey) failed on this machine. Plan B (keyboard hook) worked.

### Plan A: `DisabledHotkeys` + `RegisterHotKey`

All Vain processes were closed for these runs. The Snipping Tool app (Microsoft.ScreenSketch) is not installed on this machine.

| Step | `DisabledHotkeys` | Explorer | Win+Shift+S | Win+S | Win+E (control) |
|---|---|---|---|---|---|
| Baseline | absent | original | 1409 | 1409 | not probed |
| Value set, no restart | `S` | original | 1409 | 1409 | not probed |
| Value set, Explorer restarted | `S` | restarted | 1409 | 1409 | 1409 |
| Control, Explorer restarted | `SE` | restarted | 1409 | 1409 | 1409 |
| Reverted, Explorer restarted | absent | restarted | not probed | not probed | not probed |

Error 1409 means "hotkey already registered". Win+Shift+E and Win+Shift+Q registered fine in every run.

- The Win+E control is the key result. With `E` in the value and Explorer restarted, Win+E stayed taken. So Explorer on build 26300 ignores `DisabledHotkeys` after an Explorer restart.
- A sign-out and sign-in might still apply the value. That run did not happen, because it closes every open program. Even if it works, every takeover change would need a sign-out, which is poor UX.
- Other screenshot tools (Vain Tools, ShareX, Greenshot, Lightshot) often hold Win+Shift+S. In that case RegisterHotKey returns 1409 no matter what the registry says. The tray warning should say that another program may own the hotkey.
- The registry was restored at the end: value absent, Explorer restarted.

### Plan B: `WH_KEYBOARD_LL` hook

`spike_hook.exe` installs a low-level keyboard hook on its main thread and swallows the S of Win+Shift+S. It injects an unassigned key (VK 0xE8) before Win goes up, so Windows does not read the release as a lone Win tap that opens Start.

| Run | Caught | Catch latency | Start or Search opened | Hook callback average | Hook callback max |
|---|---|---|---|---|---|
| With dummy key | yes | 0.39 ms | no | 0.017 ms | 0.099 ms |
| Without dummy key | yes | 0.36 ms | no | 0.006 ms | 0.034 ms |

- The hook works while Explorer still holds the hotkey, because low-level hooks run before hotkey dispatch.
- Start did not open even without the dummy key, because Shift counts as a key pressed between Win down and Win up. The dummy key stays as a guard.
- The callback costs microseconds per keystroke. The daemon still has no thread and no timer, since the hook runs on its message loop.
- These runs used synthetic input (`SendInput`). A run with real key presses (`spike_hook --hold 30`) is still needed.

Plan B risks:

1. If the callback exceeds `LowLevelHooksTimeout` (about 1 s), Windows skips the hook, and it removes the hook without notice after repeated timeouts. The daemon thread must never block: no long file I/O, no synchronous network, and no waiting on the capture process.
2. Windows does not call a medium-integrity hook while an elevated window has focus. With an elevated app in front, Win+Shift+S goes to Windows. This is untested and needs a run on the "Foreground app elevated" row.
3. Some antivirus tools flag keyboard hooks. PowerToys uses the same technique, which makes false positives less likely, though still possible.

## 1b. Change to PLAN.md section 8 (accepted 2026-12-17)

Plan B is now the default way to take over Win+Shift+S. RegisterHotKey stays the method for any other hotkey a user picks. `takeover_windows_handler=true` turns the hook on. The registry route is out of the plan, so the installer and uninstaller never touch Explorer settings. The hook spike still needs runs on Windows 10 22H2 and on a stable Windows 11 build (24H2 or 25H2).

## 2. GDI versus DXGI capture

10 cold runs per backend. Each run is a fresh process spawned with `CreateProcessW`, which matches the daemon spawning `PicoShot.exe`. Medians:

| Backend | Spawn to main | Grab all monitors | Spawn to all grabbed | Private commit | Peak working set | D3D loaded |
|---|---|---|---|---|---|---|
| GDI, `SRCCOPY\|CAPTUREBLT` | 4.6 ms | 24.4 ms (22.7 to 26.6) | 29.1 ms | 16.8 MB | 39.9 MB | no |
| GDI, `SRCCOPY` only | 4.4 ms | 24.2 ms (23.4 to 25.5) | 28.7 ms | 16.8 MB | 39.9 MB | no |
| DXGI Desktop Duplication | 4.6 ms | 172.8 ms (170.3 to 176.7) | 177.9 ms | 73.5 MB | 56.8 MB | yes |

Per monitor:

| Backend | Monitor | Median | Black frames |
|---|---|---|---|
| GDI | 1080x1920 portrait | 13.1 ms | 0 of 10 |
| GDI | 1920x1080 | 11.2 ms | 0 of 10 |
| DXGI | first output (includes D3D11 device creation) | 159.1 ms | 0 of 10 |
| DXGI | second output (device reused) | 4.8 ms | 0 of 10 |

Conclusions:

1. GDI stays the v1 default. It reaches "all monitors grabbed" 29 ms after spawn, leaving about 120 ms of the 150 ms budget for Direct2D setup and the first frame.
2. DXGI alone takes 178 ms cold, which breaks the 150 ms budget before any window exists. Nearly all of it is D3D11 device creation on the first output. DXGI fits only as the fallback for a black GDI frame, as PLAN.md 4.1 already says.
3. `CAPTUREBLT` costs nothing measurable here (24.4 ms against 24.2 ms). Keep it.
4. DXGI returns a rotated monitor in panel orientation. The portrait 1080x1920 monitor came back as a 1920x1080 texture with rotation 2 (90 degrees). A DXGI backend must rotate the buffer. The first spike version crashed on exactly this.
5. Not measured yet: 4K, HDR, borderless and exclusive fullscreen games.

## 3. Daemon idle footprint

`spike_idle.exe`, built with the PLAN.md 3.4 flags (static CRT, /O1 /Os, /GL, /LTCG, /OPT:REF, /OPT:ICF, no exceptions, no RTTI). Exe size 105,472 bytes. Measured 20 s after start, then CPU over the next 30 s.

| Variant | Private commit | Working set | Private working set | Threads | CPU in 30 s |
|---|---|---|---|---|---|
| Message loop only, no window | 944 KB | 268 KB | 60 KB | 1 | 0 ms |
| Hidden window + RegisterHotKey | 1,116 KB | 464 KB | 72 KB | 1 | 0 ms |
| Hidden window + hotkey + tray icon (the real daemon shape) | 1,360 KB | 240 KB | 60 KB | 1 | 0 ms |

Notes:

- The process has 4 threads 1 second after start and 1 thread after 20 seconds. The extra 3 are Windows loader worker threads (parallel DLL loading). They exit on their own. PicoShot creates none.
- Task Manager's Memory column shows the private working set, so users will see about 60 KB.
- The 10 minute CPU check from PLAN.md section 9 has not run yet. The 30 s window showed 0 ms.

## 4. Mixed DPI, one overlay per monitor

`spike_dpi.exe` checks per monitor: window rect equals monitor rect, window DPI equals monitor DPI, every captured pixel decodes to its own (x, y), and `WM_MOUSEMOVE` at each corner and the center reaches the right overlay with the right client coordinates.

Run on 2026-12-17 with DISPLAY1 and DISPLAY3: 2 monitors, 0 failures.

- The portrait monitor's top edge sits above the primary, at y = -351.
- All 4,147,200 pixels across both monitors decoded exactly, so the overlay maps 1:1 to physical pixels.
- The overlay covered the Windows 11 taskbar fully. No pixel of the taskbar showed through.
- All 10 cursor probes reached the right overlay with the right client coordinates, including negative screen coordinates.
- No `WM_DPICHANGED` arrived at window creation.

Mixed DPI is still untested. Both monitors run at 100%, and DISPLAY2 (125%, left of the primary) stayed off.

## Three biggest risks in PLAN.md

1. The Win+Shift+S takeover. Explorer holds the hotkey, and on build 26300 the registry route fails (section 1). The keyboard hook works, but it misses keys while an elevated window has focus, and Windows can remove it without notice.
2. The 20 to 40 MB capture budget. With two 1080p monitors, the GDI grab alone peaks at 39.9 MB working set (16.8 MB private). Direct2D and DirectWrite add more on top. Two monitors will probably pass 40 MB in Phase 2. PLAN.md should say which counter the budget uses: private commit or peak working set.
3. Capture correctness on unusual setups: rotated monitors (DXGI bug found), HDR and games (GDI black frames), mixed DPI (untested). Each produces a wrong screenshot for some users and is invisible on the developer's machine.

## Proposed changes to PLAN.md

1. Section 4.1: the DXGI fallback must handle output rotation, and it costs about 170 ms cold, so it runs only when a GDI frame is black.
2. Section 9: name the memory counter for the capture budget. Proposal: private commit for the budget, peak working set recorded beside it.
3. Section 8: the keyboard hook becomes the default takeover. The registry route is dropped (section 1b).
4. docs/BUILD.md (Phase 1): MSVC object paths are limited to 250 characters, so a deep checkout folder breaks CMake. `build.cmd` takes a short build folder as its argument.

## Decisions received

Minimum OS is Windows 10 22H2 (build 19045). The other answers are in PLAN.md section 15.

## Runs still needed

| Run | Why | Who |
|---|---|---|
| `spike_hook --hold 30` with real key presses | The injected-key result needs a real-keyboard check | Developer at this PC |
| `spike_hook --hold 30` with an elevated window in front | Whether the hook misses keys under UIPI | Developer at this PC |
| `spike_dpi` with DISPLAY2 on | Mixed DPI and a monitor left of the primary | Claude, when the monitor is on |
| All spikes on Windows 10 22H2, including the registry test | Second OS in the support matrix | Developers |
| Registry test on stable Windows 11 24H2 or 25H2 | Build 26300 is a preview build and may behave differently | Developers |
| `spike_capture` on a 4K monitor and with HDR on | Memory and latency at 4K, HDR colors | Developers |
| `spike_capture` over a borderless and an exclusive fullscreen game | Black frame check | Developers |

Steps are in `spikes/README.md`.
