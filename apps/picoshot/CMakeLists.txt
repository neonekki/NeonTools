cmake_minimum_required(VERSION 3.24)
project(PicoShot VERSION 0.1.1 LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "PicoShot builds for x64 only.")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "PicoShot builds with MSVC only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT

# No exceptions and no RTTI anywhere (PLAN.md 3.1 and 3.4).
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
add_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/GR->
    $<$<COMPILE_LANGUAGE:CXX>:/EHs-c->
)
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _HAS_EXCEPTIONS=0
                        _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)

# Size first. /GS stays on: it costs a few bytes and guards every stack buffer.
set(CMAKE_CXX_FLAGS_RELEASE "/O1 /Os /GL /Gy /DNDEBUG")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO")
set(CMAKE_STATIC_LINKER_FLAGS_RELEASE "/LTCG")

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)
set(PICOLIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/picolib)   # shared Pico code
configure_file(src/common/version.h.in ${GEN_DIR}/version.h @ONLY)
configure_file(res/PicoShot.manifest.in ${GEN_DIR}/PicoShot.manifest @ONLY)

# Shared code: settings parser, paths, hotkey strings, logging. No UI.
add_library(picoshot_common STATIC
    ${PICOLIB_DIR}/ini.cpp
    src/common/settings.cpp
    src/common/hotkey_spec.cpp
    src/common/paths.cpp
    src/common/log.cpp
)
target_include_directories(picoshot_common PUBLIC src ${GEN_DIR} ${PICOLIB_DIR})
target_link_libraries(picoshot_common PUBLIC shell32 ole32 advapi32)

# Picod.exe, the Pico supervisor: one tray icon, the capture hotkey, PicoStart as a child,
# PicoBar re-applied after Explorer restarts. It replaced PicoShotd.exe.
# shortcut: Picod builds in PicoShot's project because it reuses picoshot_common; give it a root CMake when the Hub needs one.
set(PICOD_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../picod)
configure_file(${PICOD_DIR}/Picod.manifest.in ${GEN_DIR}/Picod.manifest @ONLY)
add_executable(Picod WIN32
    ${PICOD_DIR}/main.cpp
    ${PICOD_DIR}/apps.cpp
    ${PICOD_DIR}/hotkey.cpp
    ${PICOD_DIR}/tray.cpp
    ${PICOD_DIR}/startup.cpp
    ${PICOD_DIR}/settings_menu.cpp
    ${PICOD_DIR}/picod.rc
    ${GEN_DIR}/Picod.manifest
)
target_include_directories(Picod PRIVATE res ${PICOD_DIR})
# The resource compiler's dependency scan misses ICON and RCDATA files: list them so a
# changed icon or default settings file rebuilds the exe.
set_source_files_properties(${PICOD_DIR}/picod.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/PicoShot.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/settings.default.ini")
target_link_libraries(Picod PRIVATE picoshot_common user32)

# Capture core: grab, crop, encode, clipboard, file names. No UI, so other tools can reuse it.
add_library(picoshot_core STATIC
    src/core/capture.cpp
    src/core/export.cpp
    src/core/filename.cpp
    src/core/winlist.cpp
)
target_link_libraries(picoshot_core PUBLIC picoshot_common gdi32 user32 ole32 oleaut32 windowscodecs shcore dwmapi)

# Annotation: the canvas, the shapes, the tools and their registry, the document with undo.
add_library(picoshot_tools STATIC
    src/tools/canvas.cpp
    src/tools/shape.cpp
    src/tools/doc.cpp
    src/tools/render.cpp
    src/tools/registry.cpp
    src/tools/pen.cpp
    src/tools/rect.cpp
    src/tools/arrow.cpp
    src/tools/text.cpp
    src/tools/blur.cpp
    src/tools/effect.cpp
)
target_link_libraries(picoshot_tools PUBLIC picoshot_core)

# Capture process. The overlay draws with GDI. WIC is delay-loaded: it maps only when a
# capture is encoded (PLAN.md 9, speed rules).
add_executable(PicoShot WIN32
    src/app/main.cpp
    src/app/overlay.cpp
    src/app/modebar.cpp
    src/app/toolbar.cpp
    src/app/toast.cpp
    src/app/saveas.cpp
    res/app.rc
    ${GEN_DIR}/PicoShot.manifest
)
target_include_directories(PicoShot PRIVATE res)
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/PicoShot-small.ico")
target_link_libraries(PicoShot PRIVATE picoshot_tools dwmapi delayimp)
target_link_options(PicoShot PRIVATE /DELAYLOAD:windowscodecs.dll)

# Unit tests (console).
add_executable(picoshot_tests tests/unit_tests.cpp)
target_link_libraries(picoshot_tests PRIVATE picoshot_tools)
target_compile_definitions(picoshot_tests PRIVATE PICOSHOT_SOURCE_DIR=L"${CMAKE_SOURCE_DIR}")

enable_testing()
add_test(NAME unit COMMAND picoshot_tests)
