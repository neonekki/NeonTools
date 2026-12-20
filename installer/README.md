# Pico installer

`PicoSetup.exe` is an Inno Setup installer (`Pico.iss`). Build it with the root `build.cmd`, or with `installer\build.cmd <staged folder>` once `out\Pico` exists. It needs Inno Setup 6.7 or newer and the Visual Studio C++ tools for `PicoSetupHelper.exe`.

## What it installs

| Component | Folder in `C:\Program Files\Pico` | Can be left out |
|---|---|---|
| `core`: Picod (tray, hotkeys) and the Hub | root, `Hub\` | no |
| `picostart` | `PicoStart\` | yes |
| `picobar` | `PicoBar\` | yes |
| `picoshot` | `PicoShot\` | yes |

The chosen apps start out turned on for every user: setup writes `defaults.ini`, and Picod copies that choice into a user's settings the first time it runs for them. A user's later on/off choice in the Hub wins. An app left out shows "Not installed" in the Hub. Leaving an app out of an update removes its folder.

Tasks:
- `autostart` (on by default) adds the `Pico` value under `HKLM\...\Run`, so Picod starts at every sign-in. With PicoStart in a first install, setup also blocks Windows' own Start host from the next restart (`PicoStart -stock defer`), so no user sees an admin prompt for PicoStart.
- `desktopicon` (off by default) puts a Pico Hub shortcut on the desktop.

## Silent install, for an AME playbook or a script

```
PicoSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
PicoSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /COMPONENTS="picostart,picoshot"
PicoSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /TASKS="autostart,desktopicon" /DIR="D:\Pico" /LOG="C:\Windows\Temp\Pico.log"
"C:\Program Files\Pico\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
```

- `/COMPONENTS` lists the apps; `core` is always installed. With no `/COMPONENTS` a first install gets all three, and an update keeps the earlier choice.
- `/TASKS` replaces the default task list; `/MERGETASKS="!autostart"` takes one task out and keeps the rest.
- Always pass `/NORESTART`: without it a silent install restarts Windows by itself when a restart is needed.
- Exit codes are Inno Setup's: 0 done, 2 cancelled, 1 and 3 to 7 failed. Details are in the `/LOG` file and in `%TEMP%\PicoSetup.log` (the helper's own log).
- A restart is needed when explorer held a Pico DLL that changed. Setup then sets `RebootRequired=1` in the key below. AME playbooks restart at the end anyway.
- A silent uninstall keeps users' settings. An interactive one asks.
- Setup may run as SYSTEM or TrustedInstaller. It then starts nothing, and Picod starts at the next sign-in through `autostart`. Run as an admin user, it starts Picod for that user right away (interactive installs and updates only).

## Reading what is installed (Toolkit)

`HKLM\Software\Synergy-Tweaks\Pico`:

| Value | Example |
|---|---|
| `Version` | `0.2.0`, the suite |
| `InstallDir` | `C:\Program Files\Pico` |
| `Components` | `core,picostart,picobar,picoshot` |
| `Picod`, `Hub`, `PicoStart`, `PicoBar`, `PicoShot` | each app's own version; an app left out has no value |
| `RebootRequired` | `1` while a restart is needed to finish |

```powershell
Get-ItemProperty 'HKLM:\Software\Synergy-Tweaks\Pico' -ErrorAction SilentlyContinue
```

The Apps & Features entry is `HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{F119F1EA-6392-4459-BDC1-FF6D1B96ECCE}_is1`.

## Updating from 0.1.x

0.1.x had its own installer. The first Inno install removes its exes from the install root, its `Uninstall.exe` and its Apps entry (`helper prepare`), so one entry remains.
