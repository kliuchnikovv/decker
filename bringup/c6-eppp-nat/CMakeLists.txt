cmake_minimum_required(VERSION 3.16)
# eppp_link pulled by the IDF component manager from src/idf_component.yml.
# No EXTRA_COMPONENT_DIRS (Task 1 finding: it clobbers PlatformIO's `src` main).
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(c6_eppp_nat)
