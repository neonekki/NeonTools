# NeonStart

The Start and search menu of [NeonTools](../../README.md). It opens on the Win key and the Start button. The code is in `src/Src/NeonStart`.

| File | What |
|---|---|
| `main.cpp` | Window, layouts (Modern, Classic, Bar), input, settings page, idle memory (`Trim()`), injecting the hook |
| `motion.h` | The animation styles as data: curves, springs, distances |
| `gfx.cpp` | Direct2D, DirectWrite and Composition |
| `search.cpp` | Ranking, calculator, commands, file search, `-selftest` |
| `shell.cpp` | Installed apps, icons, jump lists, launching |
| `prefs.cpp` | `settings.ini` and `state.json` in `%APPDATA%\NeonStart` |
| `install.cpp` | Blocking and restoring Windows' own Start and Search hosts, elevation |
| `neonhook.cpp` | `NeonHook.dll`, the only part that runs inside explorer |
| `neonlog.h` | The log both write: `%LOCALAPPDATA%\NeonStart\neonstart.log` |

`src/Src/NeonStart/build.cmd` builds the exe and the DLL. `NeonStart.exe -selftest` returns the number of failed checks, and the root build runs it. The version is in `NeonStart.rc` and `neonlog.h`; change both.

## How a press opens the menu

1. NeonStart puts `NeonHook.dll` into explorer's taskbar thread with a `WH_GETMESSAGE` hook. The DLL pins itself, then the injection hook is removed.
2. The Win key: the DLL patches `ShellRegisterHotKey` in twinui, so explorer sends `SC_TASKLIST` to Progman, and the DLL eats that message. Older builds go through the launcher's `ShowStartView`, which it patches too.
3. The Start button: the DLL eats the left click and acts on release.
4. The DLL posts `NeonStart.Toggle` to the menu window. With no menu window it posts `NeonTools.OpenStart` to Neond, which starts NeonStart as its child.

## How search ranks

The scores are in `Search()` in `search.cpp`: whole name, start of the name, start of a later word, initials, one typo. Apps opened from NeonStart (the last 40, in `state.json`) and apps Windows counts as often started get up to 300 points more. Uninstallers, manuals and setup shortcuts lose 250 until their own word is typed. Settings sit just below apps, at most 6 of them. Files come after, newest first, then the web row.

Keys: Up, Down, Page Up and Page Down move, Tab changes the filter, Enter opens, Ctrl+Shift+Enter opens an app as administrator.

## Rules

- Never wait inside explorer. The hook posts one message and returns.
- Call `AllowSetForegroundWindow` before the toggle message, or the menu opens without the keyboard.
- NeonStart loads the DLL with `DONT_RESOLVE_DLL_REFERENCES`: it must never run in NeonStart's own process.
- Never send `WM_CLOSE` to explorer's "Critical Error" dialog. It signs out or restarts the PC.
- Never test the menu with synthetic arrow keys and Enter. That pressed Shut down on 2026-12-18.
- No dependency on WSearch or StartMenuExperienceHost. With the index off, file search walks the folders for up to 400 ms.
- Idle memory stays under 10 MB (`Trim()`). Software rendering (WARP) uses 62 MB and 30 threads while open, the GPU 99 MB and 65.
