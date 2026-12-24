############################################################################
# apps/graphics/vk_runtime/Makefile (ViewKiln engine is only wired for CMake)
#
# SPDX-License-Identifier: Apache-2.0
#
# Author: Ceytrain
#
############################################################################

include $(APPDIR)/Make.defs
ifeq ($(CONFIG_GRAPHICS_VK_RUNTIME),y)
$(error ViewKiln requires the NuttX CMake build)
endif

PROGNAME = $(CONFIG_GRAPHICS_VK_RUNTIME_PROGNAME)
PRIORITY = $(CONFIG_GRAPHICS_VK_RUNTIME_PRIORITY)
STACKSIZE = $(CONFIG_GRAPHICS_VK_RUNTIME_STACKSIZE)

CSRCS = vk_rt_port.c
ifeq ($(CONFIG_CCM4211_DMA2D),y)
CSRCS += vk_dma2d_target.c
endif

MAINSRC = vk_runtime_main.c

include $(APPDIR)/Application.mk
