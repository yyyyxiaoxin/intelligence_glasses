# The following five lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

if("$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/managed_components")
endif()
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(glasses_test_26_9_27)
