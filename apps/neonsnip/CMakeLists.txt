cmake_minimum_required(VERSION 3.24)
project(NeonSnip VERSION 0.10.1 LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "NeonSnip builds for x64 only.")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "NeonSnip builds with MSVC only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT

# No exceptions and no RTTI anywhere.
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
set(NEONLIB_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../libs/neonlib)   # shared NeonTools code
configure_file(src/common/version.h.in ${GEN_DIR}/version.h @ONLY)
configure_file(res/NeonSnip.manifest.in ${GEN_DIR}/NeonSnip.manifest @ONLY)

# Shared code: settings parser, paths, hotkey strings, logging. No UI.
add_library(neonsnip_common STATIC
    ${NEONLIB_DIR}/ini.cpp
    src/common/settings.cpp
    src/common/hotkey_spec.cpp
    src/common/paths.cpp
    src/common/log.cpp
)
target_include_directories(neonsnip_common PUBLIC src ${GEN_DIR} ${NEONLIB_DIR})
target_link_libraries(neonsnip_common PUBLIC shell32 ole32 advapi32)

# Neond.exe, the NeonTools supervisor: one tray icon, the capture hotkey, NeonStart as a child,
# NeonBar re-applied after Explorer restarts.
# shortcut: Neond builds in NeonSnip's project because it reuses neonsnip_common; give it a root CMake when the Hub needs one.
set(NEOND_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../../neond)
configure_file(${NEOND_DIR}/Neond.manifest.in ${GEN_DIR}/Neond.manifest @ONLY)
add_executable(Neond WIN32
    ${NEOND_DIR}/main.cpp
    ${NEOND_DIR}/apps.cpp
    ${NEOND_DIR}/hotkey.cpp
    ${NEOND_DIR}/tray.cpp
    ${NEOND_DIR}/startup.cpp
    ${NEOND_DIR}/neond.rc
    ${GEN_DIR}/Neond.manifest
)
target_include_directories(Neond PRIVATE res ${NEOND_DIR})
# The resource compiler's dependency scan misses ICON and RCDATA files: list them so a
# changed icon or default settings file rebuilds the exe.
set_source_files_properties(${NEOND_DIR}/neond.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/NeonTools.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/settings.default.ini")
target_link_libraries(Neond PRIVATE neonsnip_common user32)

# Capture core: grab, crop, encode, clipboard, file names. No UI, so other tools can reuse it.
add_library(neonsnip_core STATIC
    src/core/capture.cpp
    src/core/export.cpp
    src/core/filename.cpp
    src/core/winlist.cpp
)
target_link_libraries(neonsnip_core PUBLIC neonsnip_common gdi32 user32 ole32 oleaut32 windowscodecs shcore dwmapi)

# Annotation: the canvas, the shapes, the tools and their registry, the document with undo.
add_library(neonsnip_tools STATIC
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
target_link_libraries(neonsnip_tools PUBLIC neonsnip_core)

# Speed over size for the per-pixel loops only.
set_source_files_properties(src/core/capture.cpp src/core/export.cpp src/tools/canvas.cpp src/tools/effect.cpp
    src/tools/render.cpp PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:/O2>")

# Capture process. The overlay draws with GDI. WIC is delay-loaded: it maps only when a
# capture is encoded.
add_executable(NeonSnip WIN32
    src/app/main.cpp
    src/app/overlay.cpp
    src/app/modebar.cpp
    src/app/toolbar.cpp
    src/app/toast.cpp
    src/app/saveas.cpp
    res/app.rc
    ${GEN_DIR}/NeonSnip.manifest
)
target_include_directories(NeonSnip PRIVATE res)
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/NeonTools-small.ico")
target_link_libraries(NeonSnip PRIVATE neonsnip_tools dwmapi delayimp)
target_link_options(NeonSnip PRIVATE /DELAYLOAD:windowscodecs.dll)

# Unit tests (console).
add_executable(neonsnip_tests tests/unit_tests.cpp)
target_link_libraries(neonsnip_tests PRIVATE neonsnip_tools)
target_compile_definitions(neonsnip_tests PRIVATE NEONSNIP_SOURCE_DIR=L"${CMAKE_SOURCE_DIR}")

enable_testing()
add_test(NAME unit COMMAND neonsnip_tests)
