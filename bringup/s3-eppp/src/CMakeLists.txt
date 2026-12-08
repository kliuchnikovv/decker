# PlatformIO registers `src` as the project MAIN component (__idf_src), which
# implicitly depends on every other component — the arduino framework (added via
# EXTRA_COMPONENT_DIRS, its component name is NOT "arduino") and the managed
# eppp_link (from idf_component.yml). So NO REQUIRES line: adding one here with a
# non-existent name like "arduino" makes IDF fail to resolve it. Matches the
# platform's own espidf-arduino-blink example.
idf_component_register(SRCS "main.cpp" INCLUDE_DIRS ".")
