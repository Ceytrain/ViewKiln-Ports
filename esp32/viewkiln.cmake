# Include before ESP-IDF project.cmake. Keep customer components intact.
if(NOT VK_ROOT)
    get_filename_component(VK_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../runtime" ABSOLUTE)
endif()
get_filename_component(VK_ROOT "${VK_ROOT}" ABSOLUTE)
if(NOT EXISTS "${VK_ROOT}/sources.cmake")
    message(FATAL_ERROR "Set -DVK_ROOT=<Runtime SDK directory>")
endif()
if(VK_FIXED_IDS)
    get_filename_component(VK_FIXED_IDS "${VK_FIXED_IDS}" ABSOLUTE)
endif()
list(APPEND EXTRA_COMPONENT_DIRS "${VK_ROOT}/ports/esp32/components"
                                "${CMAKE_CURRENT_LIST_DIR}/components")
