# Performance log

These rows predate the rename and Neond: `NeonSnipd.exe` was the standalone daemon that Neond replaced. Neond has no rows yet. The scripts and `spike_*` programs named here are in the git history.

One row per build or phase. A regression in idle memory is a bug.

Test machine 1: Windows 11 Pro 26H2 build 26300, RTX 3080, SDR.
- Phase 0 and 1: 1920x1080 + 1080x1920 portrait, both 100%.
- From Phase 2: 3 monitors. 1920x1080 at 100% (primary), 2560x1440 at 125% left of it, 1080x1920 portrait at 100% right of it, 351 px higher.

## Daemon idle

| Date | Build | Exe size | Private commit | Private working set | Threads after 20 s | CPU, 30 s |
|---|---|---|---|---|---|---|
| 2026-12-17 | Phase 0 `spike_idle --tray` | 105,472 B | 1,360 KB | 60 KB | 1 | 0 ms |
| 2026-12-17 | Phase 1 `NeonSnipd.exe` 0.1.0, fresh start, hook armed, 60 s after start | 158,208 B | 1,388 KB | 104 KB | 1 | 0 ms (60 s, smoke test) |
| 2026-12-17 | Phase 1, after the smoke test (commands, reloads, Explorer restart) | 158,208 B | 1,440 KB | 484 KB | 1 | 0 ms (60 s) |
| 2026-12-18 | Phase 2 `NeonSnipd.exe`, after the smoke test | 158,720 B | 1,440 KB | 472 KB | 1 | 0 ms |

Phase 1 notes:

- Windows starts 3 thread-pool workers during startup (shell and registry calls). They exit after about 30 s. At 30 s, 45 s, 60 s, 90 s and 120 s the count was 1.
- The working set is trimmed after startup and after each tray menu use. Commands and reloads do not trim, which is why the private working set after the smoke test is 484 KB.
- Hotkey to capture process `wWinMain`: 6 ms and 9 ms in two smoke runs (hook path, placeholder NeonSnip.exe 143,360 B).
- 10 minute run (fresh start, no input after 60 s): 0 ms CPU between t=60 s and t=660 s. At t=660 s: 1,464 KB commit, 460 KB private working set, 3 threads. The 2 extra threads are Windows thread-pool workers. The daemon received some window message (probably a system broadcast) and Windows started them; they exit after about 30 s idle.

## Capture process

| Date | Build | Monitors | Spawn to all grabbed | Private commit | Peak working set | Exe size |
|---|---|---|---|---|---|---|
| 2026-12-17 | Phase 0 `spike_capture gdi` | 2 x 1080p | 29.1 ms median of 10 | 16.8 MB | 39.9 MB | 163,840 B |
| 2026-12-17 | Phase 0 `spike_capture dxgi` | 2 x 1080p | 177.9 ms median of 10 | 73.5 MB | 56.8 MB | 163,840 B |

Phase 2 timings come from the debug log of `tests/capture_smoke.ps1`: the daemon stamps `QueryPerformanceCounter` at the hotkey and passes it with `--t0`. "Visible" is taken after `DwmFlush` returns, once the uncloaked overlay windows were composed. Peak values come from `GetProcessMemoryInfo` at exit, after copy and save.

Memory columns are in KB (1,024 bytes), as `GetProcessMemoryInfo` reports them.

| Date | Build | Monitors | Hotkey to `wWinMain` | Grab, all monitors | Hotkey to visible overlay | Peak private commit | Peak working set | Exe size |
|---|---|---|---|---|---|---|---|---|
| 2026-12-18 | Phase 2 first try, Direct2D hardware render targets | 3 (see above) | 5 to 9 ms | 44 to 52 ms | 233 to 251 ms (15 runs) | 159,512 to 164,632 KB | 120,140 to 124,776 KB | 165,376 B |
| 2026-12-18 | Phase 2 first try, Direct2D software render targets | 3 | (started directly) | 46 ms | 96 ms after `wWinMain` (1 run) | 144,388 KB | 193,264 KB | 165,376 B |
| 2026-12-18 | Phase 2 `NeonSnip.exe` 0.1.0, GDI overlay | 3 | 5 to 6 ms | 43 to 50 ms | 91 to 100 ms (21 runs) | 33,588 to 33,720 KB | 76,608 to 77,052 KB | 163,840 B |
| 2026-12-18 | Phase 3 `NeonSnip.exe` 0.1.0, mode bar, window list | 3 | 5 to 8 ms | 44 to 52 ms | 95 to 103 ms (35 runs) | see below | see below | 177,152 B |
| 2026-12-18 | Phase 4 `NeonSnip.exe` 0.1.0, toolbar, annotation | 3 | 5 to 7 ms | 44 to 57 ms | 96 to 113 ms (48 runs) | see below | see below | 223,232 B |
| 2026-12-18 | Phase 5: icon, blur, Save As, toast, sound, crash watch | 3 | 5 to 9 ms | 47 to 58 ms | 102 to 122 ms (56 runs), median 109 ms; a game was running | 34,208 to 90,496 KB (region to all monitors) | see below | 256,512 B |
| 2026-12-18 | Phase 4 plus black bars, 3 palette dots, color picker, thickness slider | 3 | 5 to 7 ms | 44 to 54 ms | 98 to 106 ms (51 runs), median 102 ms | 34,208 to 90,392 KB (region to all monitors) | see Phase 4 | 232,448 B |

Phase 2 notes:

- The three frames take 8,100 + 14,400 + 8,100 = 30,600 KB. The GDI overlay, the crop and the encoders add about 3,000 KB on top. The frames are the floor.
- Direct2D was dropped for the overlay. Hardware render targets load the GPU driver: the overlay showed about 140 ms later and the commit was about 126,000 KB higher. Software render targets cost about 110,000 KB more, probably a back buffer and a bitmap copy per monitor (3 x 30,600 KB). See ARCHITECTURE.md.
- The peak working set is above the commit because it also counts shared pages: system DLL code and fonts. Those are not this process's private memory.
- Grab time grew from 24 ms (2 monitors, Phase 0) to about 48 ms with the third, 2560x1440 monitor. It is about half of the hotkey-to-visible time.
- Foreground: a plain `SetForegroundWindow` failed in all 21 hotkey runs. The injected zero-distance mouse move (step 2) worked in all 21.

Phase 3 notes:

- Foreground step 2 worked in all 35 Phase 3 runs.
- The window list takes under 1 ms (9 windows on screen). It is built between the grab and the overlay.
- Peak private commit depends on what is selected, because the crop is a copy and the clipboard gets a second copy:

| Selection | Peak private commit | Peak working set |
|---|---|---|
| Region 400 x 300, cancel or confirm | 33,768 to 33,868 KB | 77,448 to 77,736 KB |
| One 1920x1080 monitor (Fullscreen) | 40,644 to 40,716 KB | 84,312 to 84,636 KB |
| One 2560x1440 monitor (Fullscreen) | 46,956 KB | 90,620 KB |
| All 3 monitors, 5560 x 1920 with gaps | 93,732 to 93,784 KB | 138,032 to 138,048 KB |

- All monitors: the frames (30,600 KB) and the crop (41,700 KB) exist together for a moment, then the `CF_DIBV5` copy (41,700 KB) and the PNG bytes. Building the clipboard bitmap straight from the frames would save one 41,700 KB copy. Not done yet.

Phase 4 notes:

- Hotkey to visible overlay: median 103 ms in the 10 timed runs, against about 100 ms in Phase 3. The cause of the 3 ms is not measured. Foreground step 2 worked in all 48 runs.
- Peak private commit and working set at exit, by selection:

| Selection | Peak private commit | Peak working set |
|---|---|---|
| Region 400 x 300, with or without annotations | 34,220 to 34,468 KB | 77,900 to 78,436 KB |
| One 1920x1080 monitor | 41,200 to 41,300 KB | 84,932 to 85,224 KB |
| One 2560x1440 monitor | 47,516 KB | 91,244 KB |
| All 3 monitors, 5560 x 1920 | 88,272 to 88,424 KB | 133,856 to 134,164 KB |

- The region peak grew about 600 KB over Phase 3: the canvas mask (one band, up to 2560 x 128 bytes) and the toolbar.
- Paint cost after the first frame, from the `paint:` log line, full 1920x1080 selection, zigzag pen strokes drawn one after another:

| Strokes drawn | Paints | Average per paint | Max per paint |
|---|---|---|---|
| 0 (F key only) | 3 | 3,109 us | 8,476 us |
| 10 | 1,983 | 722 us | 8,494 us |
| 60 | 11,886 | 716 us | 8,592 us |

  The max is the full-monitor repaint after F. The average stays flat as strokes pile up, because a pen move repaints only its newest segment.
- Export: 60 strokes drawn into a 1920x1080 image in 16 ms, 5 shapes into 1001 x 561 in 2 ms.

Picker and slider notes (same day, after Phase 4):

- `NeonSnip.exe` grew 9,216 B (223,232 to 232,448 B). `NeonSnipd.exe` is unchanged at 158,720 B.
- Paint cost, 1001 x 541 selection, one session each: dragging across the color square 456 paints, 1,364 us average, 7,621 us max; dragging the slider 120 paints, 1,830 us average, 2,404 us max. Both counts include the selection drag before the popover opened.
- Hotkey to visible overlay and peak commit are within the Phase 4 ranges. Foreground step 2 worked in all 51 runs.

Phase 5 notes:

- Sizes: `NeonSnip.exe` 256,512 B (+24,064 B: blur, Save As, toast, the 8,750 B small icon). `NeonSnipd.exe` 224,768 B (+66,048 B, almost all the 66,014 B icon with its 256 px PNG).
- The timed runs ran while the user was playing a game, so the 102 to 122 ms range (median 109 ms, Phase 4: 103 ms) is probably inflated by the game's CPU and GPU load. Rerun on an idle machine before release.
- Save As loads the shell's dialog code: peak commit was 67,232 KB in a 1001 x 541 capture, against about 34,500 KB without it. That memory returns when the process exits.
- Blur paint and export cost are not measured yet.
- Daemon idle: one 30 s run showed 46.9 ms CPU (3 scheduler ticks) and failed the zero-CPU check. A game was running and the daemon's keyboard hook sees every key press, so the cause is not settled. Rerun when the machine is idle; the new `MsgWaitForMultipleObjectsEx` loop is the other suspect.


Phase 6 and frosted bars (2026-12-18): `NeonSnip.exe` 259,072 B (+2,560 B for the frosted panels), `NeonSnipd.exe` 225,792 B (+1,024 B for `--startup` and `--uninstall`). Frost paint cost is not measured: the user asked to skip test runs and test by hand. Each frosted panel keeps one cached buffer of about (width + 80) x (height + 80) x 4 bytes, about 330 KB for the toolbar at 100% scaling.
