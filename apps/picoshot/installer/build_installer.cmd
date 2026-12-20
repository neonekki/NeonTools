@echo off
rem Builds PicoShot (Release) and the installer.
rem   installer\build_installer.cmd [build folder]
rem Needs Inno Setup 6.3+ (ISCC.exe on PATH or in its default folder).
setlocal
set "REPO=%~dp0.."
set "BUILD=%~1"
if "%BUILD%"=="" set "BUILD=%REPO%\out"

call "%REPO%\build.cmd" "%BUILD%" Release || exit /b 1

rem ISCC: PATH, then the per-user install (winget --scope user), then the machine-wide ones.
set "ISCC="
for %%I in (iscc.exe) do if not "%%~$PATH:I"=="" set "ISCC=%%~$PATH:I"
if not defined ISCC if exist "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe" set "ISCC=%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
if not defined ISCC if exist "%ProgramFiles%\Inno Setup 6\ISCC.exe" set "ISCC=%ProgramFiles%\Inno Setup 6\ISCC.exe"
if not defined ISCC (
    echo Inno Setup 6 not found. Install it: winget install JRSoftware.InnoSetup
    exit /b 1
)
"%ISCC%" /Q "/DBuildDir=%BUILD%" "%~dp0PicoShot.iss" || exit /b 1
echo Installer written to %~dp0out
