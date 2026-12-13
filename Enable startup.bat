@echo off
REM Double-click this to make TaskbarLite apply itself at every login.
setlocal
cd /d "%~dp0"

if not exist "%~dp0TaskbarLite.exe" (
    echo TaskbarLite.exe is not in this folder.
    echo Keep this file next to TaskbarLite.exe and TaskbarLiteTap.dll.
    echo.
    pause
    exit /b 1
)

"%~dp0TaskbarLite.exe" --install
if errorlevel 1 (
    echo.
    echo Could not enable startup - see %TEMP%\TaskbarLite.log
    echo.
    pause
    exit /b 1
)

echo.
echo Enabled. From now on TaskbarLite starts with Windows and applies the look
echo using the run mode chosen in setup: lite applies once and exits, full
echo leaves a small notification-area icon.
echo.
echo Use "Disable startup.bat" in this folder to undo the login part.
echo.
pause