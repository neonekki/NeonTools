# Pico

Monorepo for the Pico suite (public, alpha). Plan and owner decisions: `docs/PLAN.md`.

## Layout

| Folder | What |
|---|---|
| `apps/picostart` | Start and search menu (`PicoStart.exe`, `PicoHook.dll`). |
| `apps/picoshot` | Screenshot tool. Its `docs/INTEGRATION.md` numbers are a public contract: never renumber |
| `apps/picobar` | Taskbar styling (`TaskbarLite.exe`, `TaskbarLiteTap.dll`). Imported from the TaskbarLite project. Apply-only: Picod runs it, the Hub edits its settings |
| `picod` | `Picod.exe`, the supervisor: one tray icon (left click opens the Hub; right click: Hub, Take screenshot, Restart, Exit), one Run value (`Pico`), PicoShot's capture hotkey, PicoStart as a child, `TaskbarLite.exe --apply --picod` after Explorer restarts. Built by `apps/picoshot/CMakeLists.txt`; it replaced PicoShotd.exe |
| `hub` | `PicoHub.exe`, WinUI 3 (C++/WinRT), built by MSBuild from the root build into `out\Pico\Hub\`. Home (on/off and status through Picod), one page per app built from `apps/*/settings.schema.json` (embedded at build time), About. PicoStart's page only turns it on or off and opens PicoStart's own settings |
| `installer` | `PicoSetup.exe`, built with Inno Setup 6.7+ from `Pico.iss` by `build.ps1` (admin, `C:\Program Files\Pico`, one Apps entry, `unins000.exe`, silent switches for playbooks; see `installer/README.md`). `helper.cpp` builds `PicoSetupHelper.exe` for what Inno cannot do: stop Pico and unhook PicoHook.dll, remove the 0.1.x layout, start programs unelevated through explorer, lift PicoStart's Start block. Never set `CloseApplications=yes`: Restart Manager would close explorer. Suite version: `installer/version.h`, shared with the Hub |
| `libs/picolib` | Code shared by the apps: `ini.h` (keeps comments and unknown keys on write), `ini_values.h` (bool, int, #RRGGBB, named choices) |
| `docs` | Suite plan |

## Build

`build.cmd` at the root builds all three apps and runs PicoShot's unit tests. It needs Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. It copies every binary into `out\Pico` (the install layout) and prints `ALL_BUILD_OK` on success. Run `out\Pico\Pico.exe` (Picod) to try the suite; `Pico.exe --uninstall` quits it and removes its Run value.

## Task Manager rule: every Pico process sits in the one Pico group

The user requires every process of the suite, now and in future, to show under one collapsible "Pico (n)" group in Task Manager, like "Vain Tools (2)". Measured on build 26300: Task Manager groups processes that share an exe file name and descend from the group's first process; the AppUserModelID does not group them. So every new process must:

1. Be named `Pico.exe`: the root one is Picod, every other sits in its own folder (`PicoStart\`, `PicoShot\`, `PicoBar\`, `Hub\`). Rename at staging in the root `build.cmd`, or with `<TargetName>` for MSBuild projects (WinUI loads `<TargetName>.pri`, so never rename its exe afterwards).
2. Carry a VERSIONINFO FileDescription with its short name (PicoStart, PicoShot...). Task Manager shows that as the row name; without it the row reads "Pico.exe".
3. Be started by Picod (or by a process Picod started), never by explorer, the Hub's shell calls or a scheduled task.
4. Not be brand new while the user looks: Task Manager shows a process that is a few hundred ms old as a loose row outside the group. PicoShot's capture freezes the screen at that moment, so Picod keeps one capture process waiting (`--standby`, woken by an event). Do the same for any process that would show a window or freeze the screen right after it starts.
5. Be added to the installer: a `[Files]` entry in `installer/Pico.iss` under its component, and the old name to `RemoveOldLayout` in `installer/helper.cpp` when an exe is renamed or moved. A new DLL that explorer loads also needs the `Changed`/`MoveAsideIfLocked` pair and a hash from `build.ps1`.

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
- A release (mark it as a pre-release while alpha): bump `installer/version.h`, run `build.cmd`, publish `out\PicoSetup.exe` and `out\SHA256SUMS.txt` as release `v<version>` of the `neonekki/Pico` repo. The Hub's update check reads `Pico-releases`, which does not exist yet, so it reports no update.
- Source is public at `github.com/neonekki/Pico`.
- A new setting needs a line in the app's `settings.schema.json`, or the Hub does not show it.
- Each app's on/off switch is `[general] enabled` in its own settings.ini. Picod reads those; it keeps no list of its own.
- PicoStart under Picod runs with `-child`: no tray icon, no Ctrl+Alt+Z, and turning it off exits it. PicoHook.dll asks Picod (`Pico.OpenStart`) to start a missing PicoStart, so it stays Picod's child.

## Status and license

- The project is public and alpha. "Pico" is a working name, not final branding; keep names in one place where possible so a rename stays cheap.
- License: PolyForm Noncommercial 1.0.0 (`LICENSE`, its `Required Notice` line credits neonekki); no commercial use without the author's permission. Versions before this change were MIT. Credit Open-Shell as PicoStart's origin in `THIRD_PARTY_NOTICES.md`.
