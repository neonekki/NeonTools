@echo off
rem Builds every Pico app (Release x64). Each app keeps its own build script and output folder.
setlocal
call "%~dp0apps\picostart\src\Src\PicoStart\build.cmd" || (echo PicoStart build failed & exit /b 1)
call "%~dp0apps\picoshot\build.cmd" || (echo PicoShot build failed & exit /b 1)
call "%~dp0apps\picobar\build.bat" || (echo PicoBar build failed & exit /b 1)
rem One flat folder, laid out like the install: PicoHook.dll finds PicoStart.exe beside it,
rem TaskbarLite.exe finds its TAP, Picod finds every app.
set "DIST=%~dp0out\Pico"
if not exist "%DIST%" mkdir "%DIST%"
for %%f in (
  "apps\picoshot\out\Picod.exe" "apps\picoshot\out\PicoShot.exe"
  "apps\picostart\src\build\bin\Release64\PicoStart.exe" "apps\picostart\src\build\bin\Release64\PicoHook.dll"
  "apps\picobar\TaskbarLite.exe" "apps\picobar\TaskbarLiteTap.dll"
) do copy /y "%~dp0%%~f" "%DIST%\" >nul || (echo could not copy %%~f & exit /b 1)
echo.
echo Pico: %DIST%
echo ALL_BUILD_OK
