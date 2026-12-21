<p align="center"><img src="docs/images/neontools.png" alt="NeonTools logo" width="140"></p>

<h1 align="center">NeonTools</h1>

**Small, fast Windows 11 tools that live in one tray icon.**
A Start and search menu, a screenshot tool and a taskbar styler, all managed from one settings app.

> [!WARNING]
> **Alpha software.** NeonTools (formerly Pico) is unfinished. Expect bugs, missing features and changes between releases. Some pieces hook into `explorer.exe`, so test on a machine you can restart, and keep a restore point.

## What is in it

| App | What it does |
|---|---|
| **NeonStart** | Replaces the Windows 11 Start menu and search. Pinned apps and folders, most used list, app and file search with a web fallback, Classic, Modern and Bar layouts, themes. No dependency on WSearch or StartMenuExperienceHost. Idle memory target: under 10 MB |
| **NeonSnip** | Replaces Win+Shift+S. Press the hotkey, pick a region, window or screen, mark it up, copy or save. While idle, one waiting process uses under 1 MB. No network access, no telemetry |
| **NeonBar** | Styles the taskbar: color and opacity, the 1px separator line, hover preview background and right-click menus. Applies once and exits, so it costs nothing while idle |
| **NeonTools Hub** | One WinUI 3 settings window. A page per app, generated from its `settings.schema.json` (NeonStart keeps its settings in its own menu), plus on/off switches, status and update check |
| **Neond** | The supervisor, a tiny resident process. Owns the tray icon, the autostart entry and the NeonSnip hotkey, runs NeonStart as its child and re-applies NeonBar after Explorer restarts |

## NeonStart layouts

Three layouts, picked on NeonStart's own settings page (`layout=modern|classic|bar` in `settings.ini`). Classic is the default.

| Modern | Classic |
|---|---|
| <img src="docs/images/neonstart-modern.png" alt="NeonStart Modern layout" width="420"> | <img src="docs/images/neonstart-classic.png" alt="NeonStart Classic layout" width="330"> |

**Bar**: a search bar in mid screen that grows to fit its results.

<p align="center"><img src="docs/images/neonstart-bar.png" alt="NeonStart Bar layout" width="520"></p>

**Animations**: 14 styles (Instant, Snappy, Springy, Cascade, their "2" remakes on springs, Fluid, Jelly, Zoom, Unfold, Wave, Flip, Bounce) and a speed setting. They run in the Windows compositor, at the refresh rate of the display.

## How it works

```
Neond  (resident, unelevated, hidden window)
  |- tray icon, one Run value ("NeonTools")
  |- NeonSnip's capture hotkey
  |- window messages from the Hub
  |- restarts NeonStart if it crashes, re-applies NeonBar after Explorer restarts
  `- children
       NeonStart   loads NeonHook.dll into explorer (Win key, Start button)
       NeonSnip    one waiting process, one per capture
       NeonBar     loads TaskbarLiteTap.dll into explorer (taskbar XAML), then exits
       Hub         when opened
```

- Every NeonTools process is named `NeonTools.exe` and starts under Neond, so Task Manager shows one collapsible **NeonTools (n)** group.
- Each app's on/off switch is `[general] enabled` in its own `settings.ini`. Neond reads those and keeps no list of its own.
- Settings are plain INI files in `%APPDATA%\<App>\settings.ini`. Comments and unknown keys survive a rewrite.
- Only the installer needs admin rights. Everything else runs as the normal user.

The full design is in [docs/PLAN.md](docs/PLAN.md).

## Install

1. Download `NeonToolsSetup.exe` and `SHA256SUMS.txt` from the newest [release](https://github.com/neonekki/NeonTools/releases) and compare the hash.
2. Run it. The installer is **not code-signed**, so SmartScreen shows "Windows protected your PC": choose More info, then Run anyway.
3. Pick the apps you want. Open the Hub from the tray icon.

Uninstall Pico (0.4.1 and older) first. NeonTools does not take over its settings.

Silent install and uninstall switches are in [installer/README.md](installer/README.md). Windows 11 x64 is the target. Windows 10 22H2 is experimental, and NeonStart and NeonBar are marked unsupported there.

Uninstall from Apps & Features, or run `C:\Program Files\NeonTools\unins000.exe`.

## Build from source

You need Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. The installer also needs Inno Setup 6.7 or newer.

```powershell
.\build.cmd
```

This builds every app, runs NeonStart's self-check and NeonSnip's unit tests, copies the result into `out\NeonTools` and prints `ALL_BUILD_OK`. Run `out\NeonTools\NeonTools.exe` to try the suite without installing. `NeonTools.exe --uninstall` quits it and removes its Run value.

| Folder | Contents |
|---|---|
| `apps/neonstart` | Start and search menu |
| `apps/neonsnip` | Screenshot tool. Its `docs/INTEGRATION.md` numbers are a public contract |
| `apps/neonbar` | Taskbar styling |
| `neond` | The supervisor |
| `hub` | The settings app (WinUI 3, C++/WinRT) |
| `installer` | Inno Setup installer and its helper |
| `libs/neonlib` | Shared INI and settings code |
| `docs` | Design and decisions |

## Status and known limits

- Alpha: features and settings are still moving, and settings keys can change between releases.
- Tested on Windows 11 build 26300 and on stock Windows 11. Other builds may behave differently, especially NeonStart's Start button handling.
- The Hub looks for a new release on GitHub each time it opens and offers to install it. 0.6.2 and older cannot find updates: install 0.7.0 by hand once.
- Never close or kill Explorer's "Critical Error" dialog by hand. Windows may sign you out or restart.

## Credits and origin

Created by **[neonekki](https://github.com/neonekki)**.

- **NeonStart began as a fork of [Open-Shell](https://github.com/Open-Shell/Open-Shell-Menu)** (the continuation of Classic Shell by Ivo Beltchev). Its Start hook first used Open-Shell's DLL and was later rewritten. Open-Shell's MIT license is reproduced in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **NeonBar descends from TaskbarLite**, also by neonekki.
- JSON parsing in NeonStart uses [nlohmann/json](https://github.com/nlohmann/json) (MIT).

## License

[PolyForm Noncommercial 1.0.0](LICENSE): **anyone may use, change and share NeonTools for free, but not for commercial purposes**, and must pass on the license and the `Required Notice` line that credits neonekki. For commercial use, ask neonekki. Third-party parts keep their own licenses, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
