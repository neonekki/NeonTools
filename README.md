# PicoStart

Fast, dark, standalone Windows search for SynergyOS. Jet-black UI, Everything IPC, apps/Settings, calculator & units.

English UI only; no online/weather/speedtest cards; no Start Menu Styler capture.

## Build

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Requires Visual Studio 2022+ (MSVC x64) and [Everything](https://www.voidtools.com/) running for file search.

CI: `.github/workflows/build.yml` uploads `PicoStart-windows-x64`.

## Run

`build\PicoStart.exe` — **Alt+Space**. Esc hides; Enter opens/copies the selection.

Config and log: `%APPDATA%\PicoStart\`
