cmake_minimum_required(VERSION 3.16)
# Do NOT set EXTRA_COMPONENT_DIRS here (Task 1 finding): PlatformIO injects `src`
# as the project's main component and that var clobbers it. eppp_link is pulled
# by the IDF component manager from src/idf_component.yml; arduino comes from the
# pioarduino framework.
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(s3_eppp)
