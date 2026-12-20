# Pico v1 plan (revised 2026-12-20)

Replaces `Desktop\pico-v1-plan.md`. Owner: neon. Decisions below came from a question round with the owner.

## What Pico is

One suite of three apps, installed and managed only by the Pico Hub:

| App | Source today | What changes |
|---|---|---|
| PicoStart | `C:\Projects\PicoStart` | Loses its tray, Run entry and injector. Runs as a child of Picod |
| PicoShot | `C:\Projects\PicoShot` | PicoShotd is deleted. Picod owns the capture hotkey and launches `PicoShot.exe` |
| PicoBar | `C:\Projects\ClearTaskbar` (TaskbarLite) | WinUI setup window and background mode deleted. Picod injects the TAP and applies the window-level styling |

`ClearTaskbar-islands` is scrapped. The public TaskbarLite repo on GitHub is left untouched.

## Decisions

| Topic | Decision |
|---|---|
| Processes | `Picod.exe` (resident, under 2 MB idle) with `PicoStart.exe` as its child. Task Manager shows one "Pico (2)" group |
| Tray | One icon, owned by Picod. Menu: Open Hub, PicoStart/PicoShot/PicoBar toggles, Take screenshot, Restart, Exit |
| Autostart | One HKCU Run value `Pico`, present only while an app is enabled |
| Hub | WinUI 3, self-contained, runs as the normal user, exits fully when closed. Functional UI only: the owner's partner redesigns it later |
| Admin | One UAC prompt for install and update only. Everything else runs unelevated |
| Install location | `C:\Program Files\Pico\` for all users. Settings per user under `%APPDATA%\<App>\` |
| Installers | One suite installer. All three apps ship in it (they total a few MB). In the Hub, "install" an app means enable it |
| Old standalone installs | Ignored. The owner removes his own copies by hand |
| Explorer DLLs | Two: `PicoHook.dll` (Start) and `PicoBarTap.dll` (taskbar), each enabled on its own |
| Settings | `settings.ini` per app, same writer rules as PicoShot's `docs/INTEGRATION.md`. PicoStart pins and folders go to `state.json` beside it |
| Versions | Per app (PicoStart, PicoShot, PicoBar) plus a Hub/suite version |
| Repo | One private monorepo `C:\Projects\Pico`, importing the three repos with history |
| Releases | Public `Pico-releases` repo: installer, SHA256 list, changelog. The Hub checks its latest release and asks before installing |
| License | PolyForm Noncommercial 1.0.0 (decided 2026-12-21; earlier versions were MIT with a credit line). Open-Shell origin of PicoStart is credited in `THIRD_PARTY_NOTICES.md` |
| Windows | Windows 11 x64 is the target. Windows 10 22H2 is experimental: built to work, untested, PicoStart and PicoBar marked unsupported there |
| Testing | Owner's PC (Vain playbook, WSearch and StartMenuExperienceHost disabled) and his laptop (stock Windows 11) |

## Changes from the old plan, with reasons

- Hub is unelevated. Only the installer needs admin, so the elevated-Hub security checklist and UIPI problems disappear.
- No standalone installers or daemons. The owner wants one tray and one group in Task Manager.
- No contract document between repos. One monorepo shares code directly through `libs/picolib`.
- No explorer-side watchdog restarting Picod. The hooks unload when Picod's hook thread exits, so Picod must stay small and stable instead. Revisit if Picod ever crashes in practice.
- No PicoShot HKLM detection key. The Hub finds apps in its own install folder.

## Architecture

```
Picod.exe  (resident, unelevated, hidden top-level window)
  |- tray icon, Run entry
  |- RegisterHotKey: PicoShot capture, PicoStart's Ctrl+Alt+Z fallback
  |- SetWindowsHookEx into explorer: PicoHook.dll, PicoBarTap.dll
  |- TaskbarCreated -> re-inject both DLLs, re-apply taskbar window styling
  |- waits on PicoStart's process handle, restarts it with backoff
  |- named pipe (current user DACL) for the Hub
  `- children: PicoStart.exe (warm), PicoShot.exe (per capture), PicoHub.exe (when opened from tray)
explorer.exe: PicoHook.dll (Win key via twinui ShellRegisterHotKey patch, Start button via WH_MOUSE), PicoBarTap.dll (XAML diagnostics)
```

Event-driven only. The existing 1 to 3 s retry timers in TaskbarLite stay, because they fire only after a failed apply.

## Phases

Each phase ends with a stop for the owner.

1. **Monorepo.** Create `C:\Projects\Pico` with `apps/picostart`, `apps/picoshot`, `apps/picobar`, `picod/`, `hub/`, `libs/picolib/`, `installer/`. Import history with `git subtree`. One `build.cmd` builds everything. Verify: all three apps still build and run as today.
2. **Settings.** Shared INI reader and writer in picolib. PicoBar moves from `HKCU\Software\TaskbarLite` to `settings.ini` (TAP reads the file from inside explorer). PicoStart splits `settings.json` into `settings.ini` and `state.json`. Verify: no behaviour change.
3. **Picod.** Tray, Run entry, hotkeys, both injections, PicoStart child, PicoShot launch, window-level taskbar styling. Delete PicoShotd, TaskbarLite background mode and PicoStart's own tray and injector. Verify on both PCs: one tray, one Run value, one Task Manager group, idle RAM.
4. **Hub.** WinUI 3 shell, pages per app built from each app's settings schema, enable and disable, status over the pipe, Updates and About pages. TaskbarLite's setup window becomes a plain settings page.
5. **Installer and updates.** Suite installer to Program Files, uninstall, GitHub Releases check with SHA256 verification.
6. **Release.** Measure idle RAM and CPU on both PCs, write `AGENTS.md` and the unsigned-binary notice, publish to `Pico-releases`.

## Do not break

- Never send `WM_CLOSE` to explorer's "Critical Error" Shell_Dialog: it signs out or restarts the PC.
- `InitializeXamlDiagnosticsEx` must be called from inside explorer.
- Never run two hotkey owners at once.
- PicoStart must not depend on WSearch or StartMenuExperienceHost, and stays under 10 MB idle.
