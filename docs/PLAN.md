# NeonTools design and decisions

One suite of three apps (NeonStart, NeonSnip, NeonBar), run by Neond and managed from the NeonTools Hub. It was called Pico until 0.4.1. The monorepo, settings, Neond, Hub and installer are done. The suite is in public alpha.

## Decisions

| Topic | Decision |
|---|---|
| Processes | Neond is the resident supervisor. NeonStart is its child, and one NeonSnip capture process waits. Task Manager shows one "NeonTools (n)" group |
| Tray | One icon, owned by Neond. Left click opens the Hub. Right click: Hub, Take screenshot, Restart, Exit |
| Autostart | One Run value `NeonTools`: under HKLM from setup's task, else under HKCU while an app is on |
| Hub | WinUI 3, self-contained, runs as the normal user, exits fully when closed |
| Admin | One UAC prompt for install and update. NeonStart may ask when a user turns it on or off, to block or restore Windows' own Start host |
| Install location | `C:\Program Files\NeonTools\` for all users. Settings per user under `%APPDATA%\<App>\` |
| Installers | One suite installer; each app is a component. No standalone installers or daemons |
| Explorer DLLs | Two: `NeonHook.dll` (Start, loaded by NeonStart) and `TaskbarLiteTap.dll` (taskbar, loaded by NeonBar), each on its own |
| Settings | `settings.ini` per app, written by the rules in NeonSnip's `docs/INTEGRATION.md`. NeonStart's pins and most used list are in `state.json` beside it |
| Versions | Per app, plus a suite version for the Hub and the installer |
| Repo | One public monorepo, `neonekki/NeonTools`, with the history of the three former repos |
| License | PolyForm Noncommercial 1.0.0 (decided 2026-12-21; earlier versions were MIT with a credit line) |
| Windows | Windows 11 x64 is the target. Windows 10 22H2 is experimental: built to work, untested, NeonStart and NeonBar marked unsupported there |

## Reasons

- The Hub is unelevated. Only the installer needs admin, so the Hub needs no UIPI workarounds.
- Nothing in explorer watches Neond, so Neond must stay small and stable. Revisit if it ever crashes in practice.
- The Hub finds apps in its own install folder, so it needs no detection key.
- The Hub talks to Neond with window messages (NeonSnip's `docs/INTEGRATION.md`), which cost nothing while idle.

## Architecture

```
NeonTools.exe (Neond)  resident, unelevated, one hidden top-level window
  |- tray icon, Run value, NeonSnip capture hotkey, commands from the Hub
  |- waits on NeonStart's process handle; restarts it after a crash, at most 3 times a minute
  |- TaskbarCreated -> runs NeonBar again
  `- children
       NeonStart\NeonTools.exe   resident; hooks explorer with NeonHook.dll, again after TaskbarCreated
       NeonSnip\NeonTools.exe    one waiting process, one per capture
       NeonBar\NeonTools.exe     loads TaskbarLiteTap.dll into explorer, applies the look, exits
       Hub\NeonTools.exe         when opened
```

Everything waits on events. Nothing polls while idle, except NeonStart's memory check once a minute.

## Still open

- The Hub's update check reads the `neonekki/NeonTools-releases` repo, which does not exist, so it never finds an update.
- Neond's idle memory and CPU are not measured yet.
- No code signing: SmartScreen warns on install.
