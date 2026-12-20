<p align="center"><img src="docs/images/pico.png" alt="Pico logo" width="140"></p>

<h1 align="center">Pico</h1>

**Small, fast Windows 11 tools that live in one tray icon.**
A Start and search menu, a screenshot tool and a taskbar styler, all managed from one settings app.

> [!WARNING]
> **Alpha software (0.4.0-alpha).** Pico is unfinished. Expect bugs, missing features and changes between releases. Some pieces hook into `explorer.exe`, so test on a machine you can restart, and keep a restore point.
>
> **"Pico" is a working name, not the final branding.** Names, icons and some paths (`C:\Program Files\Pico`, `%APPDATA%\PicoStart`, the `Pico` Run value) will change before 1.0.

## What is in it

| App | What it does |
|---|---|
| **PicoStart** | Replaces the Windows 11 Start menu and search. Pinned apps and folders, most used list, app and file search with a web fallback, Classic, Modern and Bar layouts, themes. No dependency on WSearch or StartMenuExperienceHost. Idle memory target: under 10 MB |
| **PicoShot** | Replaces Win+Shift+S. Press the hotkey, pick a region, window or screen, mark it up, copy or save. Idle cost is about 0.5 MB. No network access, no telemetry |
| **PicoBar** | Styles the taskbar: color and opacity, the 1px separator line, hover preview background and right-click menus. Applies once and exits, so it costs nothing while idle |
| **Pico Hub** | One WinUI 3 settings window. A page per app, generated from each app's `settings.schema.json`, plus on/off switches, status and update check |
| **Picod** | The supervisor, a tiny resident process. Owns the tray icon, the autostart entry and the PicoShot hotkey, runs PicoStart as its child and re-applies PicoBar after Explorer restarts |

## PicoStart layouts

Three layouts, picked in the Hub (`layout=modern|classic|bar` in `settings.ini`).

| Modern | Classic |
|---|---|
| <img src="docs/images/picostart-modern.png" alt="PicoStart Modern layout" width="420"> | <img src="docs/images/picostart-classic.png" alt="PicoStart Classic layout" width="330"> |

**Bar**: a search bar in mid screen that grows to fit its results.

<p align="center"><img src="docs/images/picostart-bar.png" alt="PicoStart Bar layout" width="520"></p>

## How it works

```
Picod.exe  (resident, unelevated, hidden window)
  |- tray icon, one Run value ("Pico")
  |- RegisterHotKey: PicoShot capture
  |- hooks into explorer: PicoHook.dll (Start), TaskbarLiteTap.dll (taskbar XAML)
  |- TaskbarCreated -> re-inject both, re-apply taskbar styling
  |- watches PicoStart, restarts it with backoff
  |- named pipe for the Hub
  `- children: PicoStart.exe, PicoShot.exe, PicoHub.exe
```

- Every Pico process is named `Pico.exe` and starts under Picod, so Task Manager shows one collapsible **Pico (n)** group.
- Each app's on/off switch is `[general] enabled` in its own `settings.ini`. Picod reads those and keeps no list of its own.
- Settings are plain INI files in `%APPDATA%\<App>\settings.ini`. Comments and unknown keys survive a rewrite.
- Only the installer needs admin rights. Everything else runs as the normal user.

The full design is in [docs/PLAN.md](docs/PLAN.md).

## Install

1. Download `PicoSetup.exe` and `SHA256SUMS.txt` from the [latest release](https://github.com/neonekki/Pico/releases/latest) and compare the hash.
2. Run it. The installer is **not code-signed**, so SmartScreen shows "Windows protected your PC": choose More info, then Run anyway.
3. Pick the apps you want. Open the Hub from the tray icon.

Silent install and uninstall switches are in [installer/README.md](installer/README.md). Windows 11 x64 is the target. Windows 10 22H2 is experimental, and PicoStart and PicoBar are marked unsupported there.

Uninstall from Apps & Features, or run `C:\Program Files\Pico\unins000.exe`.

## Build from source

You need Visual Studio 2022 with the C++ x64 tools, CMake and Ninja. The installer also needs Inno Setup 6.7 or newer.

```powershell
.\build.cmd
```

This builds every app, runs PicoShot's unit tests, copies the result into `out\Pico` and prints `ALL_BUILD_OK`. Run `out\Pico\Pico.exe` to try the suite without installing. `Pico.exe --uninstall` quits it and removes its Run value.

| Folder | Contents |
|---|---|
| `apps/picostart` | Start and search menu |
| `apps/picoshot` | Screenshot tool. Its `docs/INTEGRATION.md` numbers are a public contract |
| `apps/picobar` | Taskbar styling |
| `picod` | The supervisor |
| `hub` | The settings app (WinUI 3, C++/WinRT) |
| `installer` | Inno Setup installer and its helper |
| `libs/picolib` | Shared INI and settings code |
| `docs` | Plan and design decisions |

## Status and known limits

- Alpha: features and settings are still moving, and settings keys can change between releases.
- The Hub is functional, not polished. A redesign is planned.
- Tested on Windows 11 build 26300 and on stock Windows 11. Other builds may behave differently, especially PicoStart's Start button handling.
- There is no auto-updater yet. The Hub's update check reports no update until a public releases feed exists.
- Never close or kill Explorer's "Critical Error" dialog by hand. Windows may sign you out or restart.

## Credits and origin

Created by **[neonekki](https://github.com/neonekki)**.

- **PicoStart began as a fork of [Open-Shell](https://github.com/Open-Shell/Open-Shell-Menu)** (the continuation of Classic Shell by Ivo Beltchev). Its Start hook first used Open-Shell's DLL and was later rewritten. Open-Shell's MIT license is reproduced in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- **PicoBar descends from TaskbarLite**, also by neonekki.
- JSON parsing in PicoStart uses [nlohmann/json](https://github.com/nlohmann/json) (MIT).

## License

[PolyForm Noncommercial 1.0.0](LICENSE): **anyone may use, change and share Pico for free, but not for commercial purposes**, and must pass on the license and the `Required Notice` line that credits neonekki. For commercial use, ask neonekki. Third-party parts keep their own licenses, see [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
