@echo off
REM Double-click this to stop TaskbarLite from starting with Windows.
setlocal
cd /d "%~dp0"

if not exist "%~dp0TaskbarLite.exe" (
    echo TaskbarLite.exe is not in this folder.
    echo Keep this file next to TaskbarLite.exe and TaskbarLiteTap.dll.
    echo.
    pause
    exit /b 1
)

"%~dp0TaskbarLite.exe" --uninstall
if errorlevel 1 (
    echo.
    echo Could not remove the startup entry - see %TEMP%\TaskbarLite.log
    echo.
    pause
    exit /b 1
)

echo.
echo TaskbarLite will no longer start with Windows, and any full-mode tray
echo app is stopped. The taskbar keeps its current look until explorer restarts.
echo.
pause