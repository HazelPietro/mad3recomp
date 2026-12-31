# Madagascar3 - ReXGlue Recompiled Project
#
# The SDK package provides rexglue_project and the rexglue_setup_* functions.

cmake_minimum_required(VERSION 3.25)
project(Madagascar3 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if (REXSDK_DIR)
  add_subdirectory("${REXSDK_DIR}" rexglue-sdk)
else ()
  find_package(rexglue 0.16.1 REQUIRED CONFIG)
endif ()
rexglue_project(Madagascar3 OUTPUT_DIR generated/default)

# Host sources. src/main.cpp stays on the executable.
set(MADAGASCAR3_HOST_SOURCES
  src/Madagascar3_hooks.cpp
  src/hud_overlay.cpp
  src/input_router.cpp
  src/recompiled_overlay.cpp
)

# OBJECT and never STATIC, an archive drops the REX_EXPORT symbols.
add_library(Madagascar3_common OBJECT ${MADAGASCAR3_HOST_SOURCES})
rexglue_setup_host_library(Madagascar3_common)

if (WIN32)
  add_executable(Madagascar3 WIN32 src/main.cpp)
else ()
  add_executable(Madagascar3 src/main.cpp)
endif ()

rexglue_setup_target(Madagascar3)
target_link_libraries(Madagascar3 PRIVATE Madagascar3_common)
if (WIN32)
  target_link_libraries(Madagascar3 PRIVATE bcrypt winmm)
  target_link_options(Madagascar3 PRIVATE "-Wl,/MAP:Madagascar3.map")
endif ()

# Pre-launch launcher: mirrors the F6 options, verifies the Xbox 360 disc image and starts the game.
if (WIN32)
  add_executable(Madagascar3Launcher WIN32 launcher/launcher.cpp)
  target_link_libraries(Madagascar3Launcher PRIVATE user32 gdi32 comctl32 comdlg32 bcrypt advapi32)
  target_link_options(Madagascar3Launcher PRIVATE
    "-Wl,/MANIFEST:EMBED"
    "-Wl,/MANIFESTINPUT:${CMAKE_CURRENT_SOURCE_DIR}/launcher/launcher.manifest"
  )
endif ()
