cmake_minimum_required(VERSION 3.16.0)

# Preserve PlatformIO-injected component dirs (including app source) and add local components.
list(APPEND EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_LIST_DIR}/components")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(ESP32-WaveMon)