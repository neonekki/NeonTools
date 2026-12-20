# Building PicoShot

## Requirements

| Item | Version |
|---|---|
| Windows | 10 22H2 or 11, x64 |
| Visual Studio 2022 or Build Tools 2022 | Workload "Desktop development with C++" (MSVC v143, Windows 11 SDK, CMake and Ninja are included) |
| Git | any |

No third-party libraries. The installer needs Inno Setup 6.3 or newer: `winget install JRSoftware.InnoSetup` (per user or machine-wide, both are found).

## Build

From any terminal:

```powershell
.\build.cmd C:\b\picoshot
```

The script finds Visual Studio with `vswhere`, loads the x64 compiler environment, configures with CMake and Ninja, builds Release, and runs the unit tests. Arguments: build folder (default `out\` in the repo) and configuration (`Release` or `Debug`).

Keep the build folder path short. MSVC fails when an object file path passes 250 characters, and CMake's scratch folders add about 120. A repo inside a deep folder (for example under `AppData`) needs an explicit short build folder like `C:\b\picoshot`.

Outputs in the build folder:

| File | What |
|---|---|
| `PicoShotd.exe` | Resident listener |
| `PicoShot.exe` | Capture process |
| `picoshot_tests.exe` | Unit tests |

## Manual CMake

In a "x64 Native Tools Command Prompt for VS 2022":

```
cmake -S . -B C:\b\picoshot -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build C:\b\picoshot
ctest --test-dir C:\b\picoshot --output-on-failure
```

## Compiler and linker flags

| Flag | Why |
|---|---|
| `/MT` (static CRT) | No VC++ redistributable needed, one less DLL to load |
| `/O1 /Os /Gy` | Smallest code |
| `/GL` + `/LTCG` | Whole-program optimization across `picoshot_common` and the exes |
| `/OPT:REF /OPT:ICF` | Drop unused and fold identical functions |
| `/GR-` | No RTTI |
| `/EHs-c-`, `_HAS_EXCEPTIONS=0` | No exceptions |
| `/W4 /permissive- /utf-8` | Warnings, standard conformance, UTF-8 sources |
| `/GS` (default, kept) | Stack buffer checks, a few bytes per function |

Manifests (`res/*.manifest.in`) set per-monitor DPI awareness v2, `asInvoker`, and Windows 10 and 11 compatibility. The version comes from `project(VERSION)` in `CMakeLists.txt`.

## Installer

```powershell
installer\build_installer.cmd C:\b\picoshot
```

Builds Release, runs the unit tests, then compiles `installer\PicoShot.iss` with ISCC into `installer\out\PicoShot-<version>-setup.exe`. The version comes from the exe's version resource, so it follows `project(... VERSION)` in CMakeLists.txt. The installer and the exes are not code-signed; SmartScreen warns on first run.

## Tests

| Test | Command | Needs |
|---|---|---|
| Unit tests | `ctest --test-dir C:\b\picoshot` | nothing |
| Daemon smoke test | `powershell -ExecutionPolicy Bypass -File tests\daemon_smoke.ps1 -BuildDir C:\b\picoshot` | A desktop session, no other PicoShot daemon running |
| Same, with Explorer restart and 10 min idle check | add `-ExplorerRestart -IdleSeconds 600` | Open File Explorer windows close |
| Capture smoke test | `powershell -ExecutionPolicy Bypass -File tests\capture_smoke.ps1 -BuildDir C:\b\picoshot` | A desktop session, no other PicoShot daemon running, hands off the mouse for about a minute |

Both smoke tests use their own settings files in `%TEMP%` (`picoshot_smoke`, `picoshot_capture`) with `start_with_windows=false`, and send synthetic key presses. The capture test also moves the mouse, replaces the clipboard, and saves into `%TEMP%\picoshot_capture\out`. It prints the timing and memory lines from the capture log at the end.

## Running a development build

```powershell
C:\b\picoshot\PicoShotd.exe --settings C:\b\picoshot-test\settings.ini
```

Without `--settings` the daemon uses the real `%APPDATA%\PicoShot\settings.ini`, creates it on first run, and adds the Run entry (default `start_with_windows=true`) pointing at the build folder. Quit with the tray menu or `PicoShotd.exe --quit`.
