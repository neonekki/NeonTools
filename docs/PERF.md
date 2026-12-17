# Performance log

One row per build or phase. A regression in idle memory is a bug.

Test machine 1: Windows 11 Pro 26H2 build 26300, RTX 3080, SDR.
- Phase 0 and 1: 1920x1080 + 1080x1920 portrait, both 100%.
- From Phase 2: 3 monitors. 1920x1080 at 100% (primary), 2560x1440 at 125% left of it, 1080x1920 portrait at 100% right of it, 351 px higher.

## Daemon idle

| Date | Build | Exe size | Private commit | Private working set | Threads after 20 s | CPU, 30 s |
|---|---|---|---|---|---|---|
| 2026-12-17 | Phase 0 `spike_idle --tray` | 105,472 B | 1,360 KB | 60 KB | 1 | 0 ms |
| 2026-12-17 | Phase 1 `PicoShotd.exe` 0.1.0, fresh start, hook armed, 60 s after start | 158,208 B | 1,388 KB | 104 KB | 1 | 0 ms (60 s, smoke test) |
| 2026-12-17 | Phase 1, after the smoke test (commands, reloads, Explorer restart) | 158,208 B | 1,440 KB | 484 KB | 1 | 0 ms (60 s) |
| 2026-12-18 | Phase 2 `PicoShotd.exe`, after the smoke test | 158,720 B | 1,440 KB | 472 KB | 1 | 0 ms |

Phase 1 notes:

- Windows starts 3 thread-pool workers during startup (shell and registry calls). They exit after about 30 s. At 30 s, 45 s, 60 s, 90 s and 120 s the count was 1.
- The working set is trimmed after startup and after each tray menu use. Commands and reloads do not trim, which is why the private working set after the smoke test is 484 KB.
- Hotkey to capture process `wWinMain`: 6 ms and 9 ms in two smoke runs (hook path, placeholder PicoShot.exe 143,360 B).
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
| 2026-12-18 | Phase 2 `PicoShot.exe` 0.1.0, GDI overlay | 3 | 5 to 6 ms | 43 to 50 ms | 91 to 100 ms (21 runs) | 33,588 to 33,720 KB | 76,608 to 77,052 KB | 163,840 B |
| 2026-12-18 | Phase 3 `PicoShot.exe` 0.1.0, mode bar, window list | 3 | 5 to 8 ms | 44 to 52 ms | 95 to 103 ms (35 runs) | see below | see below | 177,152 B |

Phase 2 notes:

- The three frames take 8,100 + 14,400 + 8,100 = 30,600 KB. The GDI overlay, the crop and the encoders add about 3,000 KB on top. The frames are the floor from PLAN.md 4.2.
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

