cmake_minimum_required(VERSION 3.16)
# microlink + wireguard_lwip are symlinked under components/ (IDF auto-discovers
# the project components/ dir). Do NOT set EXTRA_COMPONENT_DIRS here: PlatformIO
# uses it to inject `src` as the main component, so overriding it drops
# __idf_src and breaks PlatformIO's main-target detection.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(c6_microlink)
