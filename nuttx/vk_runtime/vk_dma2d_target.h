/****************************************************************************
 * apps/graphics/vk_runtime/vk_dma2d_target.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Author: Ceytrain
 *
 * ViewKiln vk_draw_target_t backed by CCM4211 DMA2D hardware acceleration
 * (REG2MEM solid fill & MEM2MEM_BLEND BGRA compositing) with automatic
 * software fallback for sub-threshold or unaligned primitives.
 ****************************************************************************/

#ifndef __APPS_GRAPHICS_VK_RUNTIME_VK_DMA2D_TARGET_H
#define __APPS_GRAPHICS_VK_RUNTIME_VK_DMA2D_TARGET_H

#include <stdint.h>
#include "hosts/vk_draw_dispatch.h"
#include "vk_rt_counters.h"

typedef struct vk_dma2d_target_s
{
  vk_host_draw_t draw;
  vk_draw_provider_t provider;
  vk_rt_counters_t *counters;
} vk_dma2d_target_t;

void vk_dma2d_target_init(FAR vk_dma2d_target_t *t,
                          FAR uint16_t *pixels,
                          int32_t ox, int32_t oy,
                          int32_t w, int32_t h);

vk_draw_target_t vk_dma2d_target_draw(FAR vk_dma2d_target_t *t);

#endif /* __APPS_GRAPHICS_VK_RUNTIME_VK_DMA2D_TARGET_H */
