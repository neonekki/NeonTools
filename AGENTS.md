# Pico

Private monorepo for the Pico suite. Plan and owner decisions: `docs/PLAN.md`.

## Layout

| Folder | What |
|---|---|
| `apps/picostart` | Start and search menu (`PicoStart.exe`, `PicoHook.dll`). Imported from `C:\Projects\PicoStart` |
| `apps/picoshot` | Screenshot tool. Imported from `C:\Projects\PicoShot`. Its `docs/INTEGRATION.md` numbers are a public contract: never renumber |
| `apps/picobar` | Taskbar styling (`TaskbarLite.exe`, `TaskbarLiteTap.dll`). Imported from `C:\Projects\ClearTaskbar`. `Setup/` (WinUI) is not built and will be deleted |
| `docs` | Suite plan |

## Build

`build.cmd` at the root builds all three apps and runs PicoShot's unit tests. It needs Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. It prints `ALL_BUILD_OK` on success.

## Rules

- Never commit `apps/picoshot/personal/`, `apps/picoshot/AGENTS.md` or `apps/picoshot/CLAUDE.md`. They are private; a pre-commit hook blocks them.
- Never send `WM_CLOSE` to explorer's "Critical Error" Shell_Dialog: it signs out or restarts the PC.
- Never run two hotkey owners or two copies of an explorer hook at once.
- PicoStart must not depend on WSearch or StartMenuExperienceHost.
