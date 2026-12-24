/****************************************************************************
 * apps/graphics/vk_runtime/vk_dma2d_target.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Author: Ceytrain
 *
 * ViewKiln vk_draw_target_t implementation using CCM4211 DMA2D for large
 * opaque fills, RGB565 copies and mask/BGRA blends, with exact clip intersection and
 * software fallback for tiny or unaligned primitives (zero global state, zero
 * dynamic allocation).
 ****************************************************************************/

#include <nuttx/config.h>

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include <arch/chip/dma2d.h>

#include "vk_dma2d_target.h"

#define VK_DMA2D_FILL_MIN_PX  64u
#define VK_DMA2D_BLIT_MIN_PX  64u

static inline uint16_t vk_rgba_to_rgb565(uint32_t rgba)
{
  uint32_t r = (rgba >> 24) & 0xffu;
  uint32_t g = (rgba >> 16) & 0xffu;
  uint32_t b = (rgba >>  8) & 0xffu;

  return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

/* The synchronous driver must release ownership on return. A non-OK result
 * after submission cannot prove that the destination is still untouched. */
static bool vk_dma2d_eligible(const vk_draw_request_t *r, uint32_t min_px)
{
  return r->dst_stride <= UINT16_MAX && !(r->dst_stride & 1) &&
         r->h <= UINT16_MAX && (uint32_t)r->w * (uint32_t)r->h >= min_px;
}

static vk_draw_result_t vk_dma2d_fill(void *ctx, const vk_draw_request_t *r)
{
  vk_dma2d_target_t *t = ctx;
  if (r->opa != 255 || !vk_dma2d_eligible(r, VK_DMA2D_FILL_MIN_PX))
    {
      return VK_DRAW_DECLINED;
    }

  int32_t left = ((uintptr_t)r->dst & 3u) != 0;
  int32_t width = (r->w - left) & ~1;
  if (width < 2) return VK_DRAW_DECLINED;

  uint16_t color = vk_rgba_to_rgb565(r->rgba);
  if (ccm4211_dma2d_fill_rgb565((uintptr_t)(r->dst + left), r->dst_stride,
                                width, r->h, color) != OK)
    {
      return VK_DRAW_FAILED;
    }

  /* Peel only after the middle span has completed. Never decline after writing. */
  if (width != r->w)
    {
      for (int32_t y = 0; y < r->h; ++y)
        {
          uint16_t *row = r->dst + (size_t)y * r->dst_stride;
          if (left) row[0] = color;
          if (width + left < r->w) row[r->w - 1] = color;
        }
    }
  if (t->counters)
    {
      t->counters->fills++;
      t->counters->fill_pixels += (uint32_t)width * r->h;
    }
  return VK_DRAW_DONE;
}

static bool vk_dma2d_can_blit(const vk_draw_request_t *r)
{
  return vk_dma2d_eligible(r, VK_DMA2D_BLIT_MIN_PX) &&
         !(((uintptr_t)r->src | (uintptr_t)r->dst | (uintptr_t)r->stride) & 3u);
}

#ifdef CCM4211_DMA2D_HAS_A8_BLEND
static vk_draw_result_t vk_dma2d_mask(void *ctx, const vk_draw_request_t *r)
{
  vk_dma2d_target_t *t = ctx;
  if (!vk_dma2d_can_blit(r) || (r->w & 3) || r->stride > UINT16_MAX)
    return VK_DRAW_DECLINED;
  if (ccm4211_dma2d_blend_a8((uintptr_t)r->src, r->stride, (uintptr_t)r->dst,
                              r->dst_stride, r->w, r->h, r->rgba >> 8, r->opa) != OK)
    return VK_DRAW_FAILED;
  if (t->counters) t->counters->masks++;
  return VK_DRAW_DONE;
}
#endif

/* B,G,R,A bytes are an ARGB8888 word on a little-endian MCU. Older
 * drivers configure packed BGRA8888, treating blue as alpha. */
#ifdef CCM4211_DMA2D_HAS_BGRA_BYTES_BLEND
static vk_draw_result_t vk_dma2d_bgra(void *ctx, const vk_draw_request_t *r)
{
  vk_dma2d_target_t *t = ctx;
  if (!vk_dma2d_can_blit(r) || r->stride / 4 > UINT16_MAX)
    return VK_DRAW_DECLINED;
  if (ccm4211_dma2d_blend_bgra_bytes((uintptr_t)r->src, r->stride / 4,
                                (uintptr_t)r->dst, r->dst_stride,
                                (uintptr_t)r->dst, r->dst_stride,
                                r->w, r->h, r->opa) != OK)
    return VK_DRAW_FAILED;
  if (t->counters) t->counters->blends++;
  return VK_DRAW_DONE;
}

#endif

static vk_draw_result_t vk_dma2d_copy(void *ctx, const vk_draw_request_t *r)
{
  vk_dma2d_target_t *t = ctx;
  if (r->opa != 255 || !vk_dma2d_can_blit(r) || (r->w & 1) ||
      r->stride / 2 > UINT16_MAX)
    return VK_DRAW_DECLINED;
  if (ccm4211_dma2d_copy_rgb565((uintptr_t)r->src, r->stride / 2,
                                (uintptr_t)r->dst, r->dst_stride,
                                r->w, r->h) != OK)
    return VK_DRAW_FAILED;
  if (t->counters) t->counters->copies++;
  return VK_DRAW_DONE;
}

static const vk_draw_provider_ops_t g_vk_dma2d_ops = {
  .run = {
    [VK_DRAW_FILL] = vk_dma2d_fill,
    [VK_DRAW_COPY] = vk_dma2d_copy,
#ifdef CCM4211_DMA2D_HAS_BGRA_BYTES_BLEND
    [VK_DRAW_BGRA] = vk_dma2d_bgra,
#endif
#ifdef CCM4211_DMA2D_HAS_A8_BLEND
    [VK_DRAW_A8] = vk_dma2d_mask,
#endif
  }
};

void vk_dma2d_target_init(FAR vk_dma2d_target_t *t,
                          FAR uint16_t *pixels, int32_t ox, int32_t oy,
                          int32_t w, int32_t h)
{
  t->provider = (vk_draw_provider_t){ &g_vk_dma2d_ops, t };
  t->counters = NULL;
  vk_host_draw_init(&t->draw, pixels, w, ox, oy, w, h, &t->provider, 1);
}

vk_draw_target_t vk_dma2d_target_draw(FAR vk_dma2d_target_t *t)
{
  return vk_host_draw_target(&t->draw);
}
