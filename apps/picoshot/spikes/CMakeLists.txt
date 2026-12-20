# Phase 0 spikes. Throwaway measurement programs, not product code.
cmake_minimum_required(VERSION 3.24)
project(PicoShotSpikes CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded")   # static CRT (/MT)

# Flags from PLAN.md 3.4: size optimized, LTCG, OPT:REF/ICF, no exceptions, no RTTI.
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
set(CMAKE_CXX_FLAGS_RELEASE "/O1 /Os /GL /GS- /Gy /DNDEBUG")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO")
add_compile_options(/W4 /GR- /D_HAS_EXCEPTIONS=0 /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /DNOMINMAX /D_CRT_SECURE_NO_WARNINGS)

# Daemon footprint: GUI subsystem, like the real PicoShotd.exe.
add_executable(spike_idle WIN32 spike_idle.cpp)
target_link_libraries(spike_idle PRIVATE user32 shell32 kernel32)

# Win+Shift+S takeover probe. Console, prints results.
add_executable(spike_hotkey spike_hotkey.cpp)
target_link_libraries(spike_hotkey PRIVATE user32 advapi32)

# Plan B: low-level keyboard hook that swallows Win+Shift+S.
add_executable(spike_hook spike_hook.cpp)
target_link_libraries(spike_hook PRIVATE user32)

# GDI vs DXGI grab benchmark. D3D11/DXGI are delay-loaded so the GDI run never maps them.
add_executable(spike_capture spike_capture.cpp)
target_link_libraries(spike_capture PRIVATE user32 gdi32 d3d11 dxgi delayimp)
target_link_options(spike_capture PRIVATE /DELAYLOAD:d3d11.dll /DELAYLOAD:dxgi.dll)

# One overlay per monitor, physical pixels, mixed DPI check.
add_executable(spike_dpi spike_dpi.cpp)
target_link_libraries(spike_dpi PRIVATE user32 gdi32 shcore dwmapi)
