cmake_minimum_required(VERSION 3.16)
# Phase-3 Task 3: the deck is now an ESP-IDF project with arduino-esp32 3.x as a
# component (the A3 model), so the build needs this IDF project file.
#
# Do NOT set COMPONENT_DIRS: it is EXCLUSIVE, and PlatformIO injects `src` as
# the project main component, so setting it would drop the firmware's own
# component (the Phase-1 finding).
#
# EXTRA_COMPONENT_DIRS is a different thing: it is ADDITIVE -- ESP-IDF still
# searches `main/` and `components/` and merely adds the extra paths on top
# (see framework-espidf/tools/cmakev2/idf.cmake, __init_components). That is
# how the Doom engine gets in.
#
# arduino comes from the pioarduino framework; managed components (eppp_link,
# Task 4) from src/idf_component.yml; PlatformIO lib_deps (U8g2, LibSSH,
# NimBLE, the app symlinks, lib/deck_core) are added by PlatformIO's LDF.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# The Doom engine (upstream doomgeneric, GPLv2) is an ESP-IDF component that
# lives in the decker-doom app repository, next to the other deck apps:
#
#     ../decker-doom/components/doom
#
# The path is relative to this project, so it resolves the same way the
# PlatformIO symlinks in lib_deps do. If the app repository is missing, the
# build fails with a clear message rather than silently shipping a firmware
# without Doom.
set(DECK_DOOM_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../decker-doom"
    CACHE PATH "Path to the decker-doom app repository")
if(NOT EXISTS "${DECK_DOOM_DIR}/components/doom/CMakeLists.txt")
    message(FATAL_ERROR
        "decker-doom not found at ${DECK_DOOM_DIR}. "
        "Clone it from git@github.com:kliuchnikovv/decker-doom.git or set "
        "-DDECK_DOOM_DIR=<path>.")
endif()
list(APPEND EXTRA_COMPONENT_DIRS "${DECK_DOOM_DIR}/components")

project(decker)
