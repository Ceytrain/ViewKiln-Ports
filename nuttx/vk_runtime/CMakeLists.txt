# ##############################################################################
# apps/graphics/vk_runtime/CMakeLists.txt
#
# SPDX-License-Identifier: Apache-2.0
#
# Author: Ceytrain
#
# ##############################################################################

if(NOT CONFIG_GRAPHICS_VK_RUNTIME)
  return()
endif()
if(NOT EXISTS "${VK_ROOT}/sources.cmake")
  message(FATAL_ERROR "Set VK_ROOT to the Runtime SDK directory")
endif()

set(VK_PLATFORM_SRCS vk_rt_port.c)
if(CONFIG_CCM4211_DMA2D)
  list(APPEND VK_PLATFORM_SRCS vk_dma2d_target.c)
endif()

set(ui_stack "${CONFIG_GRAPHICS_VK_RUNTIME_STACKSIZE}")
if(NOT ui_stack)
  set(ui_stack 8192)
endif()

if(NOT CONFIG_GRAPHICS_VK_RUNTIME_ENABLE_HMR)
  file(TO_CMAKE_PATH "${VK_FIXED_IDS}" VK_FIXED_IDS)
  if(NOT EXISTS "${VK_FIXED_IDS}" OR NOT VK_FIXED_IDS MATCHES "(^|/)ui_bundle[.]h$")
    message(FATAL_ERROR "Offline mode requires -DVK_FIXED_IDS=<absolute path>/ui_bundle.h")
  endif()
  add_subdirectory("${VK_ROOT}" engine)
  # A compositing pass can re-enter the renderer while the parent is live.
  # This is a starting budget. Driver and interrupt stack use vary by board.
  file(STRINGS "${VK_FIXED_IDS}" layers REGEX "^#define UI_HOST_LAYERS 1$" LIMIT_COUNT 1)
  if(layers AND NOT CONFIG_GRAPHICS_VK_RUNTIME_STACKSIZE)
    set(ui_stack 16384)
  elseif(layers AND ui_stack LESS 16384)
    message(WARNING "Check stack use for nested painting or set GRAPHICS_VK_RUNTIME_STACKSIZE=0")
  endif()
  get_property(libs DIRECTORY "${VK_ROOT}" PROPERTY BUILDSYSTEM_TARGETS)
  foreach(lib IN LISTS libs)
    get_target_property(kind ${lib} TYPE)
    if(kind STREQUAL "STATIC_LIBRARY")
      nuttx_add_external_library(${lib})
    endif()
  endforeach()
  nuttx_add_application(
    NAME ${CONFIG_GRAPHICS_VK_RUNTIME_PROGNAME}
    SRCS fixed.c ${VK_PLATFORM_SRCS}
    STACKSIZE ${ui_stack}
    PRIORITY ${CONFIG_GRAPHICS_VK_RUNTIME_PRIORITY})
  target_link_libraries(apps_${CONFIG_GRAPHICS_VK_RUNTIME_PROGNAME} PRIVATE viewkiln_generic)
else()
  if(VK_FIXED_IDS)
    message(FATAL_ERROR "Remove VK_FIXED_IDS for the development receiver")
  endif()
  include("${VK_ROOT}/sources.cmake")
  vk_sources(VK_SRCS modules asset core scene render motion interaction vm transport workspace)
  vk_sources(VK_RENDERER backends software)
  list(APPEND VK_SRCS ${VK_RENDERER})

  set(VK_FEATURE_FLAGS)
  if(DEFINED VK_ENABLE_SERIES AND NOT VK_ENABLE_SERIES)
    list(APPEND VK_FEATURE_FLAGS -DVK_ENABLE_SERIES=0)
  endif()
  nuttx_add_application(
    NAME ${CONFIG_GRAPHICS_VK_RUNTIME_PROGNAME}
    SRCS vk_runtime_main.c ${VK_PLATFORM_SRCS} ${VK_SRCS}
    COMPILE_FLAGS ${VK_FEATURE_FLAGS} -O2 -fno-strict-aliasing -include stddef.h
    INCLUDE_DIRECTORIES "${VK_SDK_DIR}/include" "${VK_SDK_DIR}"
    STACKSIZE ${ui_stack}
    PRIORITY ${CONFIG_GRAPHICS_VK_RUNTIME_PRIORITY})
endif()
