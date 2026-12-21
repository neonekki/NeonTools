@echo off
rem Builds NeonToolsSetupHelper.exe, then NeonToolsSetup.exe with Inno Setup (build.ps1) from the staged
rem folder %1, plus ..\out\SHA256SUMS.txt for the release.
setlocal
cd /d "%~dp0"
if "%~1"=="" (echo usage: build.cmd ^<staged NeonTools folder^> & exit /b 1)
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
where cl >nul 2>nul || for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul
if not exist build mkdir build
rc /nologo /fo build\helper.res helper.rc || exit /b 1
cl /nologo /std:c++17 /EHsc /O1 /MT /W4 /DUNICODE /D_UNICODE /Fobuild\ /Fe:build\NeonToolsSetupHelper.exe helper.cpp build\helper.res ^
  /link /SUBSYSTEM:WINDOWS ole32.lib oleaut32.lib shell32.lib user32.lib advapi32.lib || exit /b 1
powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 -Dist "%~1" || exit /b 1
echo SETUP_OK
