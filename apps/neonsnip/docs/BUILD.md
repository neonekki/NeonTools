# Building NeonSnip

The root `build.cmd` builds the whole suite and is the normal way. This page is for NeonSnip and Neond alone.

```powershell
apps\neonsnip\build.cmd C:\b\neonsnip
```

The script finds Visual Studio 2022 with `vswhere`, configures with CMake and Ninja, builds Release and runs the unit tests. Arguments: build folder (default `out\` in this folder) and configuration (`Release` or `Debug`). Use a short build folder when the repo path is long, because MSVC fails on object paths over 250 characters.

| Output | What |
|---|---|
| `Neond.exe` | The supervisor, staged as `out\NeonTools\NeonTools.exe` by the root build |
| `NeonSnip.exe` | The capture process, staged as `NeonSnip\NeonTools.exe` |
| `neonsnip_tests.exe` | Unit tests, also run by `ctest --test-dir <build folder>` |

Run the suite from `out\NeonTools`: Neond starts `NeonSnip\NeonTools.exe` beside itself, so a bare build folder cannot capture. `NeonTools.exe --settings <file>` uses another NeonSnip settings file.

## Compiler and linker flags

| Flag | Why |
|---|---|
| `/MT` (static CRT) | No VC++ redistributable needed, one less DLL to load |
| `/O1 /Os /Gy` | Smallest code |
| `/GL` and `/LTCG` | Whole-program optimization across the libraries and the exes |
| `/OPT:REF /OPT:ICF` | Drop unused and fold identical functions |
| `/GR-`, `/EHs-c-`, `_HAS_EXCEPTIONS=0` | No RTTI, no exceptions |
| `/W4 /permissive- /utf-8` | Warnings, standard conformance, UTF-8 sources |
| `/GS` (default, kept) | Stack buffer checks, a few bytes per function |

The manifests set per-monitor DPI awareness v2, `asInvoker`, and Windows 10 and 11 compatibility. The version is `project(NeonSnip VERSION ...)` in `CMakeLists.txt`.
