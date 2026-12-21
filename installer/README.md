# NeonTools installer

`NeonToolsSetup.exe` is an Inno Setup installer (`NeonTools.iss`). Build it with the root `build.cmd`, or with `installer\build.cmd <staged folder>` once `out\NeonTools` exists. It needs Inno Setup 6.7 or newer and the Visual Studio C++ tools for `NeonToolsSetupHelper.exe`.

## What it installs

| Component | Folder in `C:\Program Files\NeonTools` | Can be left out |
|---|---|---|
| `core`: Neond (tray, hotkeys) and the Hub | root, `Hub\` | no |
| `neonstart` | `NeonStart\` | yes |
| `neonbar` | `NeonBar\` | yes |
| `neonsnip` | `NeonSnip\` | yes |

The chosen apps start out turned on for every user: setup writes `defaults.ini`, and Neond copies that choice into a user's settings the first time it runs for them. A user's later on/off choice in the Hub wins. An app left out shows "Not installed" in the Hub. Leaving an app out of an update removes its folder.

Tasks:
- `autostart` (on by default) adds the `NeonTools` value under `HKLM\...\Run`, so Neond starts at every sign-in. With NeonStart in a first install, setup also blocks Windows' own Start host from the next restart (`NeonStart -stock defer`), so no user sees an admin prompt for NeonStart.
- `desktopicon` (off by default) puts a NeonTools Hub shortcut on the desktop.

## Silent install, for an AME playbook or a script

```
NeonToolsSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
NeonToolsSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /COMPONENTS="neonstart,neonsnip"
NeonToolsSetup.exe /VERYSILENT /SUPPRESSMSGBOXES /NORESTART /TASKS="autostart,desktopicon" /DIR="D:\NeonTools" /LOG="C:\Windows\Temp\NeonTools.log"
"C:\Program Files\NeonTools\unins000.exe" /VERYSILENT /SUPPRESSMSGBOXES /NORESTART
```

- `/COMPONENTS` lists the apps; `core` is always installed. With no `/COMPONENTS` a first install gets all three, and an update keeps the earlier choice.
- `/TASKS` replaces the default task list; `/MERGETASKS="!autostart"` takes one task out and keeps the rest.
- Always pass `/NORESTART`: without it a silent install restarts Windows by itself when a restart is needed.
- Exit codes are Inno Setup's: 0 done, 2 cancelled, 1 and 3 to 7 failed. Details are in the `/LOG` file and in `%TEMP%\NeonToolsSetup.log` (the helper's own log).
- A restart is needed when explorer held a NeonTools DLL that changed. Setup then sets `RebootRequired=1` in the key below. AME playbooks restart at the end anyway.
- A silent uninstall keeps users' settings. An interactive one asks.
- Setup may run as SYSTEM or TrustedInstaller. It then starts nothing, and Neond starts at the next sign-in through `autostart`. Run as an admin user, it starts Neond for that user right away (interactive installs and updates only).

## Reading what is installed (Toolkit)

`HKLM\Software\NeonTools`:

| Value | Example |
|---|---|
| `Version` | `0.5.0`, the suite |
| `InstallDir` | `C:\Program Files\NeonTools` |
| `Components` | `core,neonstart,neonbar,neonsnip` |
| `Neond`, `Hub`, `NeonStart`, `NeonBar`, `NeonSnip` | each app's own version; an app left out has no value |
| `RebootRequired` | `1` while a restart is needed to finish |

```powershell
Get-ItemProperty 'HKLM:\Software\NeonTools' -ErrorAction SilentlyContinue
```

The Apps & Features entry is `HKLM\Software\Microsoft\Windows\CurrentVersion\Uninstall\{132071C2-3540-4ED4-B884-6FC06DDB581A}_is1`.

## Coming from Pico

NeonTools does not update or migrate a Pico install (0.4.1 and older). Uninstall Pico first: both would hook the same keys and the same taskbar.
