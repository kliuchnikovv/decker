# PlatformIO registers `src` as the project MAIN component (__idf_src), which
# implicitly depends on every other component (the arduino framework and any
# managed/PlatformIO libs). No REQUIRES line — adding one with a non-existent
# name makes IDF fail to resolve it. Matches bringup/s3-eppp and the platform's
# espidf-arduino example.
idf_component_register(SRCS "main.cpp" INCLUDE_DIRS ".")
