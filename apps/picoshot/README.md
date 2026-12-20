# PicoShot

A small screenshot tool for Windows 10 22H2 and Windows 11 that replaces Win+Shift+S. Press the hotkey, pick a region, window or screen, mark it up, and copy or save.

- `PicoShotd.exe` stays in the tray and waits for the hotkey (about 0.5 MB private working set when idle).
- `PicoShot.exe` starts for one capture and exits when it is done.
- Settings: right-click the tray icon, Settings. Everything else is in `%APPDATA%\PicoShot\settings.ini`, documented in [docs/SETTINGS.md](docs/SETTINGS.md).
- No network access, telemetry or auto-update.

## Install

Run `PicoShot-<version>-setup.exe`. The setup and the program are not code-signed yet, so Windows SmartScreen shows "Windows protected your PC" on first run: choose "More info", then "Run anyway".

## Build

See [docs/BUILD.md](docs/BUILD.md). Architecture: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md). Toolkit integration: [docs/INTEGRATION.md](docs/INTEGRATION.md). Releasing: [docs/RELEASE.md](docs/RELEASE.md).

## License

PolyForm Noncommercial 1.0.0: free to use, change and share for noncommercial purposes. See [LICENSE](LICENSE).
