@echo off
rem Builds Uninstall.exe, packs the staged folder %1 (it must hold everything to install, Uninstall.exe
rem is added) and builds ..\out\PicoSetup.exe plus ..\out\SHA256SUMS.txt for the release.
setlocal
cd /d "%~dp0"
if "%~1"=="" (echo usage: build.cmd ^<staged Pico folder^> & exit /b 1)
set "DIST=%~1"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
where cl >nul 2>nul || for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist build mkdir build
set "CL_FLAGS=/nologo /std:c++17 /EHsc /O1 /MT /W4 /DUNICODE /D_UNICODE"
set "LIBS=cabinet.lib propsys.lib ole32.lib oleaut32.lib shell32.lib user32.lib advapi32.lib"
set "UAC=/MANIFEST:EMBED /MANIFESTUAC:level='requireAdministrator'"

cl %CL_FLAGS% /Fobuild\ /Fe:build\pack.exe pack.cpp cabinet.lib || exit /b 1
rc /nologo /fo build\uninstall.res setup.rc || exit /b 1
cl %CL_FLAGS% /Fobuild\ /Fe:build\Uninstall.exe setup.cpp build\uninstall.res /link /SUBSYSTEM:WINDOWS %UAC% %LIBS% || exit /b 1
copy /y build\Uninstall.exe "%DIST%\" >nul || exit /b 1
build\pack.exe "%DIST%" build\payload.bin || exit /b 1
rc /nologo /DWITH_PAYLOAD /fo build\setup.res setup.rc || exit /b 1
cl %CL_FLAGS% /Fobuild\ /Fe:..\out\PicoSetup.exe setup.cpp build\setup.res /link /SUBSYSTEM:WINDOWS %UAC% %LIBS% || exit /b 1
powershell -NoProfile -Command "$h=(Get-FileHash ..\out\PicoSetup.exe -Algorithm SHA256).Hash.ToLower(); Set-Content ..\out\SHA256SUMS.txt \"$h  PicoSetup.exe\" -Encoding ascii" || exit /b 1
echo SETUP_OK
