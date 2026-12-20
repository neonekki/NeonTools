@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
cl /nologo /std:c++20 /EHsc /O2 /W3 /DUNICODE /D_UNICODE spike.cpp /link /subsystem:windows user32.lib gdi32.lib dwmapi.lib shcore.lib windowsapp.lib CoreMessaging.lib
