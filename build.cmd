@echo off
rem Builds every Pico app (Release x64). Each app keeps its own build script and output folder.
setlocal
call "%~dp0apps\picostart\src\Src\PicoStart\build.cmd" || (echo PicoStart build failed & exit /b 1)
call "%~dp0apps\picoshot\build.cmd" || (echo PicoShot build failed & exit /b 1)
call "%~dp0apps\picobar\build.bat" || (echo PicoBar build failed & exit /b 1)
rem The Hub is WinUI 3 (C++/WinRT), built with MSBuild from any Visual Studio or Build Tools with C++.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "MSBUILD="
for /f "usebackq delims=" %%m in (`"%VSWHERE%" -latest -products * -find MSBuild\**\Bin\MSBuild.exe`) do if not defined MSBUILD set "MSBUILD=%%m"
if not defined MSBUILD (echo MSBuild not found & exit /b 1)
"%MSBUILD%" "%~dp0hub\PicoHub.vcxproj" -restore -p:Configuration=Release -p:Platform=x64 -v:m -nologo || (echo Hub build failed & exit /b 1)
rem Laid out like the install. Every process is <folder>\Pico.exe so Task Manager shows one
rem Pico group; each keeps its own description (PicoStart, PicoShot...) for its row.
set "DIST=%~dp0out\Pico"
if exist "%DIST%" rmdir /s /q "%DIST%"
mkdir "%DIST%\PicoStart" "%DIST%\PicoShot" "%DIST%\PicoBar"
copy /y "%~dp0apps\picoshot\out\Picod.exe" "%DIST%\Pico.exe" >nul || (echo could not copy Picod & exit /b 1)
copy /y "%~dp0apps\picoshot\out\PicoShot.exe" "%DIST%\PicoShot\Pico.exe" >nul || (echo could not copy PicoShot & exit /b 1)
copy /y "%~dp0apps\picostart\src\build\bin\Release64\PicoStart.exe" "%DIST%\PicoStart\Pico.exe" >nul || (echo could not copy PicoStart & exit /b 1)
copy /y "%~dp0apps\picostart\src\build\bin\Release64\PicoHook.dll" "%DIST%\PicoStart\" >nul || (echo could not copy PicoHook & exit /b 1)
copy /y "%~dp0apps\picobar\TaskbarLite.exe" "%DIST%\PicoBar\Pico.exe" >nul || (echo could not copy PicoBar & exit /b 1)
copy /y "%~dp0apps\picobar\TaskbarLiteTap.dll" "%DIST%\PicoBar\" >nul || (echo could not copy the PicoBar DLL & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0hub\stage.ps1" -Dest "%DIST%\Hub" || (echo could not copy the Hub & exit /b 1)
call "%~dp0installer\build.cmd" "%DIST%" || (echo installer build failed & exit /b 1)
echo.
echo Pico: %DIST%
echo Installer: %~dp0out\PicoSetup.exe
echo ALL_BUILD_OK
