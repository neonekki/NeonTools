# Release checklist

1. Set the version in `CMakeLists.txt` (`project(PicoShot VERSION x.y.z)`). Bump `PICOSHOT_SCHEMA_VERSION` in `src/common/version.h.in` and the installer's `SchemaVersion` only for a breaking settings change.
2. `installer\build_installer.cmd C:\b\picoshot`: unit tests must pass.
3. Run the smoke suites on an idle machine (they move the mouse and press keys): `tests\capture_smoke.ps1` and `tests\daemon_smoke.ps1`.
4. Install the new setup over the previous release on Windows 10 22H2 and Windows 11. Work through the manual rows in `docs/TESTING.md`.
5. Record exe sizes, capture latency and peak memory in `docs/PERF.md`.
6. Decide the license before the first public release (PLAN.md section 2). Add the license file to the installer `[Files]` and `LicenseFile=`.
7. Tag `vx.y.z` and attach `installer\out\PicoShot-x.y.z-setup.exe` to the GitHub Release. Note that the setup is unsigned and SmartScreen will warn.
