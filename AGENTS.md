# NeonTools

Monorepo for the NeonTools suite (public, alpha). Design and owner decisions: `docs/PLAN.md`.

## Layout

| Folder | What |
|---|---|
| `apps/neonstart` | Start and search menu (`NeonStart.exe`, `NeonHook.dll`). Read the rules in its `README.md` before touching the hook |
| `apps/neonsnip` | Screenshot tool. Its `docs/INTEGRATION.md` numbers are a public contract: never renumber |
| `apps/neonbar` | Taskbar styling (`TaskbarLite.exe`, `TaskbarLiteTap.dll`). Imported from the TaskbarLite project. Apply-only: Neond runs it, the Hub edits its settings |
| `neond` | `Neond.exe`, the supervisor: one tray icon (left click opens the Hub; right click: Hub, Take screenshot, Restart, Exit), one Run value (`NeonTools`), NeonSnip's capture hotkey, NeonStart as a child, `TaskbarLite.exe --apply --neond` after Explorer restarts. Built by `apps/neonsnip/CMakeLists.txt`. Code comments also call it "the daemon" |
| `hub` | `NeonHub.exe`, WinUI 3 (C++/WinRT), built by MSBuild from the root build into `out\NeonTools\Hub\`. Home (on/off and status through Neond), one page per app built from `apps/*/settings.schema.json` (embedded at build time), About. NeonStart's page only turns it on or off and opens NeonStart's own settings |
| `installer` | `NeonToolsSetup.exe`, built with Inno Setup 6.7+ from `NeonTools.iss` by `build.ps1` (admin, `C:\Program Files\NeonTools`, one Apps entry, `unins000.exe`, silent switches for playbooks; see `installer/README.md`). `helper.cpp` builds `NeonToolsSetupHelper.exe` for what Inno cannot do: stop NeonTools and unhook NeonHook.dll, start programs unelevated through explorer, lift NeonStart's Start block. Never set `CloseApplications=yes`: Restart Manager would close explorer. Suite version: `installer/version.h`, shared with the Hub |
| `libs/neonlib` | Code shared by the apps: `ini.h` (keeps comments and unknown keys on write), `ini_values.h` (bool, int, #RRGGBB, named choices) |
| `docs` | Suite design and decisions |

## Build

`build.cmd` at the root builds all three apps, Neond, the Hub and the installer, and runs NeonStart's self-check and NeonSnip's unit tests. It needs Visual Studio 2022 with the C++ x64 tools, CMake, Ninja and Inno Setup 6.7+. CI (`.github/workflows/build.yml`) runs the same script on pushes to `main` and on pull requests, except for changes to docs alone. It copies every binary into `out\NeonTools` (the install layout) and prints `ALL_BUILD_OK` on success. Run `out\NeonTools\NeonTools.exe` (Neond) to try the suite; `NeonTools.exe --uninstall` quits it and removes its Run value.

## Task Manager rule: every NeonTools process sits in the one NeonTools group

The user requires every process of the suite, now and in future, to show under one collapsible "NeonTools (n)" group in Task Manager, like "Vain Tools (2)". Measured on build 26300: Task Manager groups processes that share an exe file name and descend from the group's first process; the AppUserModelID does not group them. So every new process must:

1. Be named `NeonTools.exe`: the root one is Neond, every other sits in its own folder (`NeonStart\`, `NeonSnip\`, `NeonBar\`, `Hub\`). Rename at staging in the root `build.cmd`, or with `<TargetName>` for MSBuild projects (WinUI loads `<TargetName>.pri`, so never rename its exe afterwards).
2. Carry a VERSIONINFO FileDescription with its short name (NeonStart, NeonSnip...). Task Manager shows that as the row name; without it the row reads "NeonTools.exe".
3. Be started by Neond (or by a process Neond started), never by explorer, the Hub's shell calls or a scheduled task.
4. Not be brand new while the user looks: Task Manager shows a process that is a few hundred ms old as a loose row outside the group. NeonSnip's capture freezes the screen at that moment, so Neond keeps one capture process waiting (`--standby`, woken by an event). Do the same for any process that would show a window or freeze the screen right after it starts.
5. Be added to the installer: a `[Files]` entry in `installer/NeonTools.iss` under its component, and a deletion of the old file in its `[InstallDelete]` when an exe is renamed or moved. A new DLL that explorer loads also needs the `Changed`/`MoveAsideIfLocked` pair and a hash from `build.ps1`.

## Settings files

| App | File | Notes |
|---|---|---|
| NeonStart | `%APPDATA%\NeonStart\settings.ini` + `state.json` | state.json holds pins and the most used list; only NeonStart writes it. |
| NeonSnip | `%APPDATA%\NeonSnip\settings.ini` | Reference: `apps/neonsnip/docs/SETTINGS.md` |
| NeonBar | `%APPDATA%\NeonBar\settings.ini` | Also read by the TAP inside explorer and ShellExperienceHost (an AppContainer). |

Tests outside the root build: `apps/neonbar/tests/settings_test.cpp` and `apps/neonstart/src/Src/NeonStart/tests/prefs_test.cpp`. Each file's header has its build line.

## Rules

- Never commit files that `.git/info/exclude` lists, and never use `git add -f` or `--no-verify`. They are private; a local pre-commit hook blocks them.
- Never send `WM_CLOSE` to explorer's "Critical Error" Shell_Dialog: it signs out or restarts the PC.
- Never run two hotkey owners or two copies of an explorer hook at once.
- NeonStart must not depend on WSearch or StartMenuExperienceHost.
- Versions: suite and Hub in `installer/version.h`; NeonSnip and Neond in `apps/neonsnip/CMakeLists.txt`; NeonStart in both `NeonStart.rc` and `neonlog.h`; NeonBar in `TaskbarLite.rc`.
- A release (mark it as a pre-release while alpha): bump `installer/version.h` and each changed app's version, run `build.cmd`, publish `out\NeonToolsSetup.exe` and `out\SHA256SUMS.txt` as release `v<version>` of the `neonekki/NeonTools` repo. The Hub's updater reads that repo's release list (pre-releases included), shows the release text, and installs `NeonToolsSetup.exe` only when it matches `SHA256SUMS.txt`: every release needs both files under those names.
- Source is public at `github.com/neonekki/NeonTools`.
- A new setting needs a line in the app's `settings.schema.json`, or the Hub does not show it.
- Each app's on/off switch is `[general] enabled` in its own settings.ini. Neond reads those; it keeps no list of its own.
- NeonStart under Neond runs with `-child`: no tray icon, no Ctrl+Alt+Z, and turning it off exits it. NeonHook.dll asks Neond (`NeonTools.OpenStart`) to start a missing NeonStart, so it stays Neond's child.

## Status and license

- The project is public and alpha. It was called Pico until 0.4.1. Nothing migrates from a Pico install: the owner decided against it, as there were no other users.
- License: PolyForm Noncommercial 1.0.0 (`LICENSE`, its `Required Notice` line credits neonekki); no commercial use without the author's permission. Versions before this change were MIT. Credit Open-Shell as NeonStart's origin in `THIRD_PARTY_NOTICES.md`.
