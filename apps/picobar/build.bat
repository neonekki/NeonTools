@echo off
setlocal
cd /d "%~dp0"

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo Visual Studio installer not found.
    exit /b 1
)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo Visual Studio with the C++ toolset was not found.
    exit /b 1
)

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1

rc /nologo /fo TaskbarLite.res TaskbarLite.rc
if errorlevel 1 exit /b 1

cl /nologo /utf-8 /DUNICODE /D_UNICODE /O1 /MT /GS- /EHsc /I..\..\libs\picolib /LD TaskbarLiteTap.cpp ..\..\libs\picolib\ini.cpp /Fe:TaskbarLiteTap.dll /link /NODEFAULTLIB:MSVCRT user32.lib advapi32.lib RuntimeObject.lib WindowsApp.lib
if errorlevel 1 exit /b 1

cl /nologo /utf-8 /DUNICODE /D_UNICODE /O1 /MT /GS- /EHsc /I..\..\libs\picolib TaskbarLite.cpp ..\..\libs\picolib\ini.cpp TaskbarLite.res /Fe:TaskbarLite.exe /link /SUBSYSTEM:WINDOWS user32.lib dwmapi.lib advapi32.lib comdlg32.lib uxtheme.lib gdi32.lib shell32.lib
if errorlevel 1 exit /b 1

del *.obj *.lib *.exp TaskbarLite.res 2>nul
echo BUILD_OK