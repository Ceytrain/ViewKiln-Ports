/****************************************************************************
 * apps/graphics/vk_runtime/vk_rt_port.h
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Author: Ceytrain
 *
 * Platform-neutral NuttX port abstraction for ViewKiln runtime:
 *   - Memory allocator (board PSRAM heap or standard memalign/free)
 *   - Monotonic millisecond clock
 *   - Display output (/dev/fb0 with optional HW blit, or /dev/lcd0)
 *   - PFB tile draw target (HW DMA2D accelerator or pure C99 software)
 ****************************************************************************/

#ifndef __APPS_GRAPHICS_VK_RUNTIME_VK_RT_PORT_H
#define __APPS_GRAPHICS_VK_RUNTIME_VK_RT_PORT_H

#include <nuttx/config.h>

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#include "viewkiln/viewkiln.h"
#include "vk_rt_counters.h"
#include "hosts/vk_draw_dispatch.h"

#ifdef CONFIG_CCM4211_DMA2D
#  include "vk_dma2d_target.h"
#endif

/* Tunable buffer sizes (Kconfig overrides with safe defaults). */

#ifdef CONFIG_GRAPHICS_VK_RUNTIME_PFB_KB
#  define VK_RT_PFB_BYTES      ((size_t)CONFIG_GRAPHICS_VK_RUNTIME_PFB_KB * 1024u)
#else
#  define VK_RT_PFB_BYTES      (32u * 1024u)
#endif

#define VK_RT_PFB_PX           (VK_RT_PFB_BYTES / sizeof(uint16_t))

#ifdef CONFIG_GRAPHICS_VK_RUNTIME_BLOB_KB
#  define VK_RT_BLOB_CAP       ((size_t)CONFIG_GRAPHICS_VK_RUNTIME_BLOB_KB * 1024u)
#else
#  define VK_RT_BLOB_CAP       (256u * 1024u)
#endif

#ifdef CONFIG_GRAPHICS_VK_RUNTIME_ARENA_MIN_KB
#  define VK_RT_ARENA_MIN      ((size_t)CONFIG_GRAPHICS_VK_RUNTIME_ARENA_MIN_KB * 1024u)
#else
#  define VK_RT_ARENA_MIN      0u
#endif

/* Display backend handle (owned by caller, zero dynamic allocation). */

enum vk_rt_disp_kind_e
{
  VK_RT_DISP_NONE = 0,
  VK_RT_DISP_CCM4211_BLIT,
  VK_RT_DISP_FB_GENERIC,
  VK_RT_DISP_LCD_DEV
};

typedef struct vk_rt_display_s
{
  int                      fd;
  int                      refresh_hz;
  uint16_t                 width;
  uint16_t                 height;
  uint16_t                 stride_px;
  uint16_t                 align_px;
  enum vk_rt_disp_kind_e   kind;
  FAR uint16_t            *fbmem;
  FAR const char          *backend_name;
} vk_rt_display_t;

/* Tile draw target (value object; zero heap allocation, zero globals). */

typedef struct vk_rt_tile_target_s
{
#ifdef CONFIG_CCM4211_DMA2D
  vk_dma2d_target_t        hw;
#else
  vk_host_draw_t           sw;
#endif
} vk_rt_tile_target_t;

static inline bool vk_rt_tile_ok(const vk_rt_tile_target_t *t)
{
#ifdef CONFIG_CCM4211_DMA2D
  return vk_host_draw_ok(&t->hw.draw);
#else
  return vk_host_draw_ok(&t->sw);
#endif
}

/* Diagnostic override only affects drawing. Keep the display path unchanged. */
static inline void vk_rt_tile_profile(vk_rt_tile_target_t *t, bool software,
                                      vk_rt_counters_t *counters)
{
#ifdef CONFIG_CCM4211_DMA2D
  t->hw.draw.software_only = software;
  t->hw.counters = counters;
#else
  (void)t;
  (void)software;
  (void)counters;
#endif
}

/* Memory allocator (PSRAM mm_heap on boards that provide one, else std). */

FAR void *vk_rt_mem_alloc(size_t alignment, size_t size);
void vk_rt_mem_free(FAR void *ptr);

/* Monotonic millisecond clock for animation ticks and FPS accounting. */

uint64_t vk_rt_now_us(void);
uint32_t vk_rt_now_ms(FAR uint32_t *last_ms);

/* Display lifecycle and tile presentation. */

int vk_rt_display_open(FAR vk_rt_display_t *disp, int angle);
void vk_rt_display_close(FAR vk_rt_display_t *disp);
int vk_rt_display_present_tile(FAR vk_rt_display_t *disp,
                               FAR const uint16_t *tile,
                               uint16_t x, uint16_t y,
                               uint16_t w, uint16_t h);
void vk_rt_display_end_frame(FAR vk_rt_display_t *disp);

/* PFB tile draw target binding (HW accelerated if available, else SW). */

void vk_rt_tile_target_init(FAR vk_rt_tile_target_t *t,
                            FAR uint16_t *pixels,
                            int32_t ox, int32_t oy,
                            int32_t w, int32_t h);
vk_draw_target_t vk_rt_tile_target_draw(FAR vk_rt_tile_target_t *t,
                                         FAR vk_draw_scratch_t *scratch);

#endif /* __APPS_GRAPHICS_VK_RUNTIME_VK_RT_PORT_H */
