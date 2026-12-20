# Pico

Private monorepo for the Pico suite. Plan and owner decisions: `docs/PLAN.md`.

## Layout

| Folder | What |
|---|---|
| `apps/picostart` | Start and search menu (`PicoStart.exe`, `PicoHook.dll`). Imported from `C:\Projects\PicoStart` |
| `apps/picoshot` | Screenshot tool. Imported from `C:\Projects\PicoShot`. Its `docs/INTEGRATION.md` numbers are a public contract: never renumber |
| `apps/picobar` | Taskbar styling (`TaskbarLite.exe`, `TaskbarLiteTap.dll`). Imported from `C:\Projects\ClearTaskbar`. `Setup/` (WinUI) is not built and will be deleted |
| `libs/picolib` | Code shared by the apps: `ini.h` (keeps comments and unknown keys on write), `ini_values.h` (bool, int, #RRGGBB, named choices) |
| `docs` | Suite plan |

## Build

`build.cmd` at the root builds all three apps and runs PicoShot's unit tests. It needs Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. It prints `ALL_BUILD_OK` on success.

## Settings files

| App | File | Notes |
|---|---|---|
| PicoStart | `%APPDATA%\PicoStart\settings.ini` + `state.json` | state.json holds pins and the most used list; only PicoStart writes it. `%LOCALAPPDATA%\PicoStart\settings.json` (0.7 and older) is read once if settings.ini is missing |
| PicoShot | `%APPDATA%\PicoShot\settings.ini` | Reference: `apps/picoshot/docs/SETTINGS.md` |
| PicoBar | `%APPDATA%\PicoBar\settings.ini` | Also read by the TAP inside explorer and ShellExperienceHost (an AppContainer). `HKCU\Software\TaskbarLite` is read once if settings.ini is missing |

Tests outside the root build: `apps/picobar/tests/settings_test.cpp` and `apps/picostart/src/Src/PicoStart/tests/prefs_test.cpp`. Each file's header has its build line.

## Rules

- Never commit `apps/picoshot/personal/`, `apps/picoshot/AGENTS.md` or `apps/picoshot/CLAUDE.md`. They are private; a pre-commit hook blocks them.
- Never send `WM_CLOSE` to explorer's "Critical Error" Shell_Dialog: it signs out or restarts the PC.
- Never run two hotkey owners or two copies of an explorer hook at once.
- PicoStart must not depend on WSearch or StartMenuExperienceHost.
