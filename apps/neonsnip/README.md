# NeonSnip

The screenshot tool of [NeonTools](../../README.md), for Windows 11 (Windows 10 22H2 is experimental). It replaces Win+Shift+S. Press the hotkey, pick a region, window or screen, mark it up, and copy or save.

- Neond owns the hotkey and the tray icon. It keeps one `NeonSnip\NeonTools.exe` waiting (well under 1 MB), which takes the next capture and then exits.
- Settings are on the Hub's NeonSnip page or in `%APPDATA%\NeonSnip\settings.ini`.
- No network access and no telemetry.

| Doc | What |
|---|---|
| [ARCHITECTURE](docs/ARCHITECTURE.md) | How Neond and the capture process work, and why |
| [BUILD](docs/BUILD.md) | Building this app alone, compiler flags |
| [SETTINGS](docs/SETTINGS.md) | Every key in `settings.ini` |
| [INTEGRATION](docs/INTEGRATION.md) | Commands, status bits and error codes for other programs (a public contract) |
| [TESTING](docs/TESTING.md) | Manual test checklist |
| [PERF](docs/PERF.md) | Measurements |
