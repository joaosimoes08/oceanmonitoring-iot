# This file was automatically generated for projects
# without default 'CMakeLists.txt' file.

FILE(GLOB_RECURSE app_sources ${CMAKE_SOURCE_DIR}/src/*.*)

# This registers your code and links the dsp library
idf_component_register(SRCS "main.c"
                       INCLUDE_DIRS "."
                       REQUIRES esp-dsp bt) # Add nimble here