# Phase 0 spikes

Test programs that answer the PLAN.md unknowns. Not product code. Findings go in `docs/PHASE0.md`.

| Program | Question |
|---|---|
| `spike_hotkey.exe` | Can PicoShot register Win+Shift+S, and does Windows still open its own snip? |
| `spike_hook.exe` | Can a low-level keyboard hook swallow Win+Shift+S while Explorer holds it? |
| `spike_capture.exe` | GDI versus DXGI: grab time and memory, cold process, every monitor |
| `spike_idle.exe` | Idle memory, threads and CPU of a minimal tray + hotkey process |
| `spike_dpi.exe` | One overlay per monitor in physical pixels, correct under mixed DPI |

## Build

Needs Visual Studio 2022 Build Tools with "Desktop development with C++".

```powershell
spikes\build.cmd C:\b\spikes
```

The argument is the build folder. Keep it short: MSVC fails on object paths over 250 characters.

## Run

Run from a PowerShell window in the build folder. Paste the full output into an issue or into `docs/PHASE0.md`, with the Windows version, GPU, monitor list and HDR state.

Monitor list, DPI, rotation and HDR:

```powershell
.\spike_capture.exe info
```

Capture benchmark, 10 cold runs per backend, results in `bench.csv`:

```powershell
.\spike_capture.exe bench gdi 10 bench.csv; .\spike_capture.exe bench gdi-nocb 10 bench.csv; .\spike_capture.exe bench dxgi 10 bench.csv
```

`RUN` columns: backend, run, spawn-to-main ms, grab ms, spawn-to-grabbed ms, commit before MB, commit after MB, peak commit MB, peak working set MB, d3d11 loaded, dxgi loaded.
`MON` columns: backend, run, monitor, x, y, width, height, grab ms, all black (1 = yes), DXGI rotation, attempts.

For games: start the game in borderless mode, alt-tab to PowerShell with the game still visible on another monitor, run one benchmark per backend, check the `all black` column. Repeat in exclusive fullscreen.

Mixed-DPI overlay test. Covers every monitor with a pattern for about 2 seconds and moves the mouse, so keep hands off:

```powershell
.\spike_dpi.exe
```

The last line reads `RESULT: N monitors, 0 failures` on success.

Daemon idle footprint (stop it from its tray icon menu afterwards):

```powershell
$p = Start-Process .\spike_idle.exe -ArgumentList '--tray' -PassThru; Start-Sleep 20; $p.Refresh(); "commit {0} KB, threads {1}" -f [int]($p.PrivateMemorySize64/1KB), $p.Threads.Count; (Get-Counter "\Process(spike_idle)\Working Set - Private").CounterSamples[0].CookedValue / 1KB
```

## Win+Shift+S takeover test

This changes one registry value and restarts Explorer. Open File Explorer windows close. Run each step and save the output.

1. Baseline. Expect error 1409 on both lines:

   ```powershell
   .\spike_hotkey.exe
   ```

2. Add `S` to `DisabledHotkeys`, keeping any letters already there, then test without restarting Explorer:

   ```powershell
   $k = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; $old = (Get-ItemProperty $k).DisabledHotkeys; Set-ItemProperty $k DisabledHotkeys "$old`S"; .\spike_hotkey.exe
   ```

3. Restart Explorer, wait for the taskbar, then test with a synthetic key press:

   ```powershell
   Stop-Process -Name explorer -Force; Start-Sleep 5; .\spike_hotkey.exe --inject
   ```

   The `RESULT:` line says who handled Win+Shift+S. The `Win+S` line says whether Search lost its shortcut.

4. Press the real keys for 20 seconds:

   ```powershell
   .\spike_hotkey.exe --hold 20
   ```

5. Revert: remove only the `S` you added, restart Explorer, rerun step 1:

   ```powershell
   $k = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Explorer\Advanced'; $v = (Get-ItemProperty $k).DisabledHotkeys -replace 'S$',''; if ($v) { Set-ItemProperty $k DisabledHotkeys $v } else { Remove-ItemProperty $k DisabledHotkeys }; Stop-Process -Name explorer -Force; Start-Sleep 5; .\spike_hotkey.exe
   ```

Add `--letters E` to steps 1 to 3 (and use `SE` in step 2) as a control: if Win+E stays taken after the restart, Explorer ignores the value on that build.

## Keyboard hook test (Plan B)

Changes nothing on the system. The hook is gone when the program exits.

```powershell
.\spike_hook.exe --inject
```

Then press the real keys for 30 seconds, and type normally to check nothing else breaks:

```powershell
.\spike_hook.exe --hold 30
```

Repeat with an elevated window in front (for example Task Manager), and note whether the catches still print.

Repeat both tests on Windows 10 22H2 and Windows 11 23H2 and 24H2, with the Snipping Tool app installed, and with "Use the Print screen key to open screen capture" on and off.
