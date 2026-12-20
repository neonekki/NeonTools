# Pico

Private monorepo for the Pico suite. Plan and owner decisions: `docs/PLAN.md`.

## Layout

| Folder | What |
|---|---|
| `apps/picostart` | Start and search menu (`PicoStart.exe`, `PicoHook.dll`). Imported from `C:\Projects\PicoStart` |
| `apps/picoshot` | Screenshot tool. Imported from `C:\Projects\PicoShot`. Its `docs/INTEGRATION.md` numbers are a public contract: never renumber |
| `apps/picobar` | Taskbar styling (`TaskbarLite.exe`, `TaskbarLiteTap.dll`). Imported from `C:\Projects\ClearTaskbar`. Apply-only: Picod runs it, the Hub edits its settings |
| `picod` | `Picod.exe`, the supervisor: one tray icon (left click opens the Hub; right click: Hub, Take screenshot, Restart, Exit), one Run value (`Pico`), PicoShot's capture hotkey, PicoStart as a child, `TaskbarLite.exe --apply --picod` after Explorer restarts. Built by `apps/picoshot/CMakeLists.txt`; it replaced PicoShotd.exe |
| `hub` | `PicoHub.exe`, WinUI 3 (C++/WinRT), built by MSBuild from the root build into `out\Pico\Hub\`. Home (on/off and status through Picod), one page per app built from `apps/*/settings.schema.json` (embedded at build time), About. PicoStart's page only turns it on or off and opens PicoStart's own settings |
| `installer` | `PicoSetup.exe` (admin, installs into `C:\Program Files\Pico`, Apps entry, Start shortcut) and `Uninstall.exe` (the same program without a payload). `pack.cpp` packs `out\Pico` into one LZMS blob. Suite version: `installer/version.h`, shared with the Hub |
| `libs/picolib` | Code shared by the apps: `ini.h` (keeps comments and unknown keys on write), `ini_values.h` (bool, int, #RRGGBB, named choices) |
| `docs` | Suite plan |

## Build

`build.cmd` at the root builds all three apps and runs PicoShot's unit tests. It needs Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. It copies every binary into `out\Pico` (the install layout) and prints `ALL_BUILD_OK` on success. Run `out\Pico\Pico.exe` (Picod) to try the suite; `Pico.exe --uninstall` quits it and removes its Run value.

Install layout: every process is named `Pico.exe`, in the root (Picod) or its app folder (`PicoStart\`, `PicoShot\`, `PicoBar\`, `Hub\`). Task Manager groups processes by exe name, so this gives one collapsible Pico group; each row shows the exe's FileDescription. The AppUserModelID alone did not group them. Keep new processes on this rule.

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
- A release: bump `installer/version.h`, run `build.cmd`, publish `out\PicoSetup.exe` and `out\SHA256SUMS.txt` as release `v<version>` of the public `Synergy-Tweaks/Pico-releases` repo. The Hub's update check reads its latest release.
- Source goes to `github.com/Synergy-Tweaks/Pico` only after the owner's own test pass.
- A new setting needs a line in the app's `settings.schema.json`, or the Hub does not show it.
- Each app's on/off switch is `[general] enabled` in its own settings.ini. Picod reads those; it keeps no list of its own.
- PicoStart under Picod runs with `-child`: no tray icon, no Ctrl+Alt+Z, and turning it off exits it. PicoHook.dll asks Picod (`Pico.OpenStart`) to start a missing PicoStart, so it stays Picod's child.
