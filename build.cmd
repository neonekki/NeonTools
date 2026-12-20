@echo off
rem Builds every Pico app (Release x64). Each app keeps its own build script and output folder.
setlocal
call "%~dp0apps\picostart\src\Src\PicoStart\build.cmd" || (echo PicoStart build failed & exit /b 1)
call "%~dp0apps\picoshot\build.cmd" || (echo PicoShot build failed & exit /b 1)
call "%~dp0apps\picobar\build.bat" || (echo PicoBar build failed & exit /b 1)
echo.
echo PicoStart:   apps\picostart\src\build\bin\Release64
echo PicoShot:    apps\picoshot\out
echo PicoBar: apps\picobar
echo ALL_BUILD_OK
