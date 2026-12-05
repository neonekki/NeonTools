cmake_minimum_required(VERSION 3.24)
project(PicoStart VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_executable(PicoStart WIN32
  src/main.cpp
  src/platform/logger.cpp
  src/settings/settings.cpp
  src/PicoStart.rc
)

target_include_directories(PicoStart PRIVATE
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)

target_compile_definitions(PicoStart PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
)

if(MSVC)
  target_compile_options(PicoStart PRIVATE /W4 /permissive- /EHsc /utf-8)
  target_link_options(PicoStart PRIVATE /SUBSYSTEM:WINDOWS)
endif()

target_link_libraries(PicoStart PRIVATE
  user32
  gdi32
  shell32
  ole32
  oleaut32
  uuid
  advapi32
  comctl32
)
