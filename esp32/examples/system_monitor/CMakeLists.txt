cmake_minimum_required(VERSION 3.16)
if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/components/waveshare_43/CMakeLists.txt"
   AND NOT EXTRA_COMPONENT_DIRS)
    message(FATAL_ERROR
        "Provide the local waveshare_43 BSP in components/waveshare_43 or set "
        "EXTRA_COMPONENT_DIRS. See Ports docs/system-monitor.md. "
        "For a board-independent example, use esp32/minimal.")
endif()
include("${CMAKE_CURRENT_LIST_DIR}/../../viewkiln.cmake")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(vk_monitor)
