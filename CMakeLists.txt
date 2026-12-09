cmake_minimum_required(VERSION 3.16)
# Phase-3 Task 3: the deck is now an ESP-IDF project with arduino-esp32 3.x as a
# component (the A3 model), so the build needs this IDF project file.
# Do NOT set EXTRA_COMPONENT_DIRS (Phase-1 finding): PlatformIO injects `src` as
# the project main component and that var clobbers it. arduino comes from the
# pioarduino framework; managed components (eppp_link, Task 4) from
# src/idf_component.yml; PlatformIO lib_deps (U8g2, LibSSH, NimBLE, the app
# symlinks, lib/deck_core, lib/microlink) are added by PlatformIO's LDF.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(decker)
