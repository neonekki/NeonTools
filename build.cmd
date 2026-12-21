@echo off
rem Builds every NeonTools app (Release x64). Each app keeps its own build script and output folder.
setlocal
call "%~dp0apps\neonstart\src\Src\NeonStart\build.cmd" || (echo NeonStart build failed & exit /b 1)
rem Its exit code is the number of failed checks (search ranking, calculator).
start "" /wait "%~dp0apps\neonstart\src\build\bin\Release64\NeonStart.exe" -selftest
if %errorlevel% neq 0 (echo NeonStart self-check failed: %errorlevel% & exit /b 1)
call "%~dp0apps\neonsnip\build.cmd" || (echo NeonSnip build failed & exit /b 1)
call "%~dp0apps\neonbar\build.bat" || (echo NeonBar build failed & exit /b 1)
rem The Hub is WinUI 3 (C++/WinRT), built with MSBuild from any Visual Studio or Build Tools with C++.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "MSBUILD="
for /f "usebackq delims=" %%m in (`"%VSWHERE%" -latest -products * -find MSBuild\**\Bin\MSBuild.exe`) do if not defined MSBUILD set "MSBUILD=%%m"
if not defined MSBUILD (echo MSBuild not found & exit /b 1)
"%MSBUILD%" "%~dp0hub\NeonHub.vcxproj" -restore -p:Configuration=Release -p:Platform=x64 -v:m -nologo || (echo Hub build failed & exit /b 1)
rem Laid out like the install. Every process is <folder>\NeonTools.exe so Task Manager shows one
rem NeonTools group; each keeps its own description (NeonStart, NeonSnip...) for its row.
set "DIST=%~dp0out\NeonTools"
if exist "%DIST%" rmdir /s /q "%DIST%"
mkdir "%DIST%\NeonStart" "%DIST%\NeonSnip" "%DIST%\NeonBar"
copy /y "%~dp0apps\neonsnip\out\Neond.exe" "%DIST%\NeonTools.exe" >nul || (echo could not copy Neond & exit /b 1)
copy /y "%~dp0apps\neonsnip\out\NeonSnip.exe" "%DIST%\NeonSnip\NeonTools.exe" >nul || (echo could not copy NeonSnip & exit /b 1)
copy /y "%~dp0apps\neonstart\src\build\bin\Release64\NeonStart.exe" "%DIST%\NeonStart\NeonTools.exe" >nul || (echo could not copy NeonStart & exit /b 1)
copy /y "%~dp0apps\neonstart\src\build\bin\Release64\NeonHook.dll" "%DIST%\NeonStart\" >nul || (echo could not copy NeonHook & exit /b 1)
copy /y "%~dp0apps\neonbar\TaskbarLite.exe" "%DIST%\NeonBar\NeonTools.exe" >nul || (echo could not copy NeonBar & exit /b 1)
copy /y "%~dp0apps\neonbar\TaskbarLiteTap.dll" "%DIST%\NeonBar\" >nul || (echo could not copy the NeonBar DLL & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0hub\stage.ps1" -Dest "%DIST%\Hub" || (echo could not copy the Hub & exit /b 1)
call "%~dp0installer\build.cmd" "%DIST%" || (echo installer build failed & exit /b 1)
echo.
echo NeonTools: %DIST%
echo Installer: %~dp0out\NeonToolsSetup.exe
echo ALL_BUILD_OK
