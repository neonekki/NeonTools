@echo off
rem Builds PicoStart.exe and PicoHook.dll (Release x64) into ..\..\build\bin\Release64.
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || exit /b 1
cd /d "%~dp0"
set OUT=..\..\build\bin\Release64
set OBJ=..\..\build\obj\PicoStart
if not exist %OUT% mkdir %OUT%
if not exist %OBJ% mkdir %OBJ%
rc /nologo /fo %OBJ%\PicoStart.res PicoStart.rc || exit /b 1
cl /nologo /Ithird_party /I..\..\..\..\..\libs\picolib /std:c++20 /EHsc /O2 /W3 /MT /DUNICODE /D_UNICODE /Fo%OBJ%\ /Fe%OUT%\PicoStart.exe main.cpp gfx.cpp shell.cpp search.cpp prefs.cpp install.cpp ..\..\..\..\..\libs\picolib\ini.cpp %OBJ%\PicoStart.res ^
  /link /subsystem:windows user32.lib gdi32.lib dwmapi.lib shcore.lib windowsapp.lib CoreMessaging.lib d2d1.lib d3d11.lib ^
  dxgi.lib dwrite.lib windowscodecs.lib shell32.lib ole32.lib advapi32.lib dxguid.lib powrprof.lib secur32.lib comdlg32.lib oleacc.lib oleaut32.lib || exit /b 1
cl /nologo /std:c++20 /O2 /W3 /MT /DUNICODE /D_UNICODE /LD /Fo%OBJ%\ /Fe%OUT%\PicoHook.dll picohook.cpp /link user32.lib ole32.lib /NOIMPLIB /NOEXP || exit /b 1
