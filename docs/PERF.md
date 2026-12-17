# Performance log

One row per build or phase. A regression in idle memory is a bug.

Test machine 1: Windows 11 Pro 26H2 build 26300, RTX 3080, 1920x1080 + 1080x1920 portrait, both 100%, SDR.

## Daemon idle

| Date | Build | Exe size | Private commit | Private working set | Threads after 20 s | CPU, 30 s |
|---|---|---|---|---|---|---|
| 2026-12-17 | Phase 0 `spike_idle --tray` | 105,472 B | 1,360 KB | 60 KB | 1 | 0 ms |
| 2026-12-17 | Phase 1 `PicoShotd.exe` 0.1.0, fresh start, hook armed, 60 s after start | 158,208 B | 1,388 KB | 104 KB | 1 | 0 ms (60 s, smoke test) |
| 2026-12-17 | Phase 1, after the smoke test (commands, reloads, Explorer restart) | 158,208 B | 1,440 KB | 484 KB | 1 | 0 ms (60 s) |

Phase 1 notes:

- Windows starts 3 thread-pool workers during startup (shell and registry calls). They exit after about 30 s. At 30 s, 45 s, 60 s, 90 s and 120 s the count was 1.
- The working set is trimmed after startup and after each tray menu use. Commands and reloads do not trim, which is why the private working set after the smoke test is 484 KB.
- Hotkey to capture process `wWinMain`: 6 ms and 9 ms in two smoke runs (hook path, placeholder PicoShot.exe 143,360 B).
- The 10 minute CPU check is recorded in the next commit.

## Capture process

| Date | Build | Monitors | Spawn to all grabbed | Private commit | Peak working set | Exe size |
|---|---|---|---|---|---|---|
| 2026-12-17 | Phase 0 `spike_capture gdi` | 2 x 1080p | 29.1 ms median of 10 | 16.8 MB | 39.9 MB | 163,840 B |
| 2026-12-17 | Phase 0 `spike_capture dxgi` | 2 x 1080p | 177.9 ms median of 10 | 73.5 MB | 56.8 MB | 163,840 B |

Hotkey to visible overlay is measured from Phase 2 on.
