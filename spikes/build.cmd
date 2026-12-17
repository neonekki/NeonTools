@echo off
rem Builds the Phase 0 spikes into spikes\out (Release, x64, flags from PLAN.md 3.4).
rem Needs Visual Studio 2022 Build Tools with the C++ workload. CMake and Ninja come with it.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio C++ tools not found & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
rem Optional first argument: build folder. Use a short path if the repo path is long,
rem because MSVC object paths are limited to 250 characters.
set "OUT=%~1"
if not defined OUT set "OUT=%~dp0out"
cmake -S "%~dp0." -B "%OUT%" -G Ninja -DCMAKE_BUILD_TYPE=Release || exit /b 1
cmake --build "%OUT%" || exit /b 1
echo Built: %OUT%
