@echo off
rem Builds NeonStart.exe and NeonHook.dll (Release x64) into ..\..\build\bin\Release64.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (echo Visual Studio C++ tools not found & exit /b 1)
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
set OUT=..\..\build\bin\Release64
set OBJ=..\..\build\obj\NeonStart
if not exist %OUT% mkdir %OUT%
if not exist %OBJ% mkdir %OBJ%
rc /nologo /fo %OBJ%\NeonStart.res NeonStart.rc || exit /b 1
cl /nologo /Ithird_party /I..\..\..\..\..\libs\neonlib /std:c++20 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE /Fo%OBJ%\ /Fe%OUT%\NeonStart.exe main.cpp gfx.cpp shell.cpp search.cpp prefs.cpp install.cpp ..\..\..\..\..\libs\neonlib\ini.cpp %OBJ%\NeonStart.res ^
  /link /subsystem:windows user32.lib gdi32.lib dwmapi.lib shcore.lib windowsapp.lib CoreMessaging.lib d2d1.lib d3d11.lib ^
  dxgi.lib dwrite.lib windowscodecs.lib shell32.lib ole32.lib advapi32.lib dxguid.lib powrprof.lib secur32.lib comdlg32.lib oleacc.lib oleaut32.lib || exit /b 1
cl /nologo /std:c++20 /O2 /W3 /MT /DUNICODE /D_UNICODE /LD /Fo%OBJ%\ /Fe%OUT%\NeonHook.dll neonhook.cpp /link user32.lib ole32.lib /NOIMPLIB /NOEXP || exit /b 1
