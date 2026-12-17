@echo off
rem Builds PicoShot (Release, x64) and runs the unit tests.
rem   build.cmd [build-folder] [Debug|Release]
rem Keep the build folder path short: MSVC fails on object paths over 250 characters.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio C++ tools not found & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "OUT=%~1"
if not defined OUT set "OUT=%~dp0out"
set "CFG=%~2"
if not defined CFG set "CFG=Release"
cmake -S "%~dp0." -B "%OUT%" -G Ninja -DCMAKE_BUILD_TYPE=%CFG% || exit /b 1
cmake --build "%OUT%" || exit /b 1
ctest --test-dir "%OUT%" --output-on-failure || exit /b 1
echo Built: %OUT%
