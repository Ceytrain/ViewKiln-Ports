/****************************************************************************
 * apps/graphics/vk_runtime/vk_rt_port.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Author: Ceytrain
 *
 * NuttX platform port for ViewKiln runtime.  All board, chip, architecture,
 * display-driver, and accelerator-specific code is isolated in this unit so
 * vk_runtime_main.c remains 100% portable across NuttX targets.
 ****************************************************************************/

#include <nuttx/config.h>

#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>

#include <nuttx/clock.h>
#include <sys/ioctl.h>

#ifdef CONFIG_VIDEO_FB
#  include <nuttx/video/fb.h>
#endif

#ifdef CONFIG_LCD_DEV
#  include <nuttx/lcd/lcd_dev.h>
#endif

#if defined(CONFIG_ARCH_BOARD_VK_EVB_2612) && defined(CONFIG_CCM4211_BOOT_SSI3)
#  include <arch/board/board.h>
#endif

#ifdef CONFIG_CCM4211_LCDC
#  include <arch/chip/lcdc.h>
#endif

#include "vk_rt_port.h"

#define VK_RT_FB_PATH   "/dev/fb0"
#define VK_RT_LCD_PATH  "/dev/lcd0"

#if defined(CONFIG_ARCH_ARMV7M) || defined(CONFIG_ARCH_ARMV8M)
#  define VK_RT_SYSTICK_RVR  (*(volatile uint32_t *)0xe000e014u)
#  define VK_RT_SYSTICK_CVR  (*(volatile uint32_t *)0xe000e018u)
#endif

/****************************************************************************
 * Public Functions — Memory & Clock
 ****************************************************************************/

FAR void *vk_rt_mem_alloc(size_t alignment, size_t size)
{
#if defined(CONFIG_ARCH_BOARD_VK_EVB_2612) && defined(CONFIG_CCM4211_BOOT_SSI3)
  return vk_evb_2612_psram_memalign(alignment, size);
#else
  return memalign(alignment, size);
#endif
}

void vk_rt_mem_free(FAR void *ptr)
{
#if defined(CONFIG_ARCH_BOARD_VK_EVB_2612) && defined(CONFIG_CCM4211_BOOT_SSI3)
  vk_evb_2612_psram_free(ptr);
#else
  free(ptr);
#endif
}

uint64_t vk_rt_now_us(void)
{

#if defined(CONFIG_ARCH_ARMV7M) || defined(CONFIG_ARCH_ARMV8M)
  uint32_t rvr = VK_RT_SYSTICK_RVR & 0x00ffffffu;

  if (rvr == 0u)
    {
      return (uint64_t)clock_systime_ticks() * USEC_PER_TICK;
    }
  else
    {
      clock_t t1;
      clock_t t2;
      uint32_t cvr;

      do
        {
          t1 = clock_systime_ticks();
          cvr = VK_RT_SYSTICK_CVR & 0x00ffffffu;
          t2 = clock_systime_ticks();
        }
      while (t1 != t2);

      uint32_t elapsed = (cvr <= rvr) ? (rvr - cvr) : 0u;
      uint64_t sub_us = ((uint64_t)elapsed * (uint64_t)USEC_PER_TICK) /
                        (uint64_t)(rvr + 1u);
      return (uint64_t)t1 * (uint64_t)USEC_PER_TICK + sub_us;
    }
#else
  struct timespec ts;

  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
#endif

}

uint32_t vk_rt_now_ms(FAR uint32_t *last_ms)
{
  uint32_t ms = (uint32_t)(vk_rt_now_us() / 1000u);

  if (last_ms != NULL)
    {
      if ((int32_t)(ms - *last_ms) < 0)
        {
          ms = *last_ms;
        }
      else
        {
          *last_ms = ms;
        }
    }

  return ms;
}

/****************************************************************************
 * Public Functions — Display Abstraction
 ****************************************************************************/

int vk_rt_display_open(FAR vk_rt_display_t *disp, int angle)
{
  if (disp == NULL)
    {
      return -EINVAL;
    }

  memset(disp, 0, sizeof(*disp));
  disp->fd = -1;

#ifdef CONFIG_VIDEO_FB
  {
    struct fb_planeinfo_s pinfo;
    int fd;

    fd = open(VK_RT_FB_PATH, O_RDWR);
    if (fd >= 0)
      {
        /* Rotation ioctl is optional on generic framebuffer drivers. */

        if (ioctl(fd, FBIOSET_ROTATION, (unsigned long)angle) < 0 &&
            errno != ENOTTY && errno != ENOSYS)
          {
            int err = errno;
            close(fd);
            errno = err;
            return -err;
          }

        memset(&pinfo, 0, sizeof(pinfo));
        if (ioctl(fd, FBIOGET_PLANEINFO, (unsigned long)&pinfo) < 0)
          {
            int err = errno;
            close(fd);
            errno = err;
            return -err;
          }

#ifdef FBIOGET_FRAMERATE
        int hz = 0;
        if (ioctl(fd, FBIOGET_FRAMERATE, (unsigned long)&hz) == OK && hz > 0)
          disp->refresh_hz = hz;
#endif
        disp->fd        = fd;
        disp->width     = (uint16_t)pinfo.xres_virtual;
        disp->height    = (uint16_t)pinfo.yres_virtual;
        disp->stride_px = (uint16_t)(pinfo.stride / sizeof(uint16_t));
        disp->fbmem     = (FAR uint16_t *)pinfo.fbmem;

#  ifdef CONFIG_CCM4211_LCDC
        disp->kind         = VK_RT_DISP_CCM4211_BLIT;
        disp->align_px     = 2u;
        disp->backend_name = "dma2d-pfb";
#  else
        disp->kind         = VK_RT_DISP_FB_GENERIC;
        disp->align_px     = 1u;
        disp->backend_name = "fb-pfb";
#  endif
        return OK;
      }
  }
#endif

#ifdef CONFIG_LCD_DEV
  {
    struct fb_videoinfo_s vinfo;
    int fd;

    (void)angle;
    fd = open(VK_RT_LCD_PATH, O_RDWR);
    if (fd >= 0)
      {
        memset(&vinfo, 0, sizeof(vinfo));
        if (ioctl(fd, LCDDEVIO_GETVIDEOINFO, (unsigned long)&vinfo) < 0)
          {
            int err = errno;
            close(fd);
            errno = err;
            return -err;
          }

        disp->fd           = fd;
        disp->width        = (uint16_t)vinfo.xres;
        disp->height       = (uint16_t)vinfo.yres;
        disp->stride_px    = (uint16_t)vinfo.xres;
        disp->align_px     = 1u;
        disp->kind         = VK_RT_DISP_LCD_DEV;
        disp->fbmem        = NULL;
        disp->backend_name = "lcddev-pfb";
        return OK;
      }
  }
#endif

  (void)angle;
  return -ENODEV;
}

void vk_rt_display_close(FAR vk_rt_display_t *disp)
{
  if (disp != NULL && disp->fd >= 0)
    {
      close(disp->fd);
      disp->fd = -1;
    }
}

int vk_rt_display_present_tile(FAR vk_rt_display_t *disp,
                               FAR const uint16_t *tile,
                               uint16_t x, uint16_t y,
                               uint16_t w, uint16_t h)
{
  if (disp == NULL || tile == NULL || w == 0u || h == 0u)
    {
      return -EINVAL;
    }

  switch (disp->kind)
    {
#ifdef CONFIG_CCM4211_LCDC
      case VK_RT_DISP_CCM4211_BLIT:
        {
          struct ccm4211_fb_blit_s blit;

          blit.src = tile;
          blit.x   = x;
          blit.y   = y;
          blit.w   = w;
          blit.h   = h;
          return ioctl(disp->fd, FBIO_CCM4211_BLIT_RECT, (unsigned long)&blit);
        }
#endif

#ifdef CONFIG_VIDEO_FB
      case VK_RT_DISP_FB_GENERIC:
        {
          if (disp->fbmem == NULL)
            {
              return -EINVAL;
            }

          for (uint16_t row = 0u; row < h; row++)
            {
              FAR uint16_t *dst = disp->fbmem +
                                  (size_t)(y + row) * (size_t)disp->stride_px +
                                  (size_t)x;
              memcpy(dst, tile + (size_t)row * (size_t)w,
                     (size_t)w * sizeof(uint16_t));
            }

#  ifdef CONFIG_FB_UPDATE
          {
            struct fb_area_s area;

            area.x = x;
            area.y = y;
            area.w = w;
            area.h = h;
            (void)ioctl(disp->fd, FBIO_UPDATE, (unsigned long)&area);
          }
#  endif
          return OK;
        }
#endif

#ifdef CONFIG_LCD_DEV
      case VK_RT_DISP_LCD_DEV:
        {
          struct lcddev_area_s area;

          area.row_start = y;
          area.row_end   = (fb_coord_t)(y + h - 1u);
          area.col_start = x;
          area.col_end   = (fb_coord_t)(x + w - 1u);
          area.stride    = (fb_coord_t)(w * sizeof(uint16_t));
          area.data      = (FAR uint8_t *)tile;
          return ioctl(disp->fd, LCDDEVIO_PUTAREA, (unsigned long)&area);
        }
#endif

      default:
        return -ENODEV;
    }
}

void vk_rt_display_end_frame(FAR vk_rt_display_t *disp)
{
#ifdef CONFIG_VIDEO_FB
  if (disp != NULL && disp->kind == VK_RT_DISP_FB_GENERIC)
    {
      struct fb_planeinfo_s pinfo;

      memset(&pinfo, 0, sizeof(pinfo));
      if (ioctl(disp->fd, FBIOGET_PLANEINFO, (unsigned long)&pinfo) == 0)
        {
          (void)ioctl(disp->fd, FBIOPAN_DISPLAY, (unsigned long)&pinfo);
        }
    }
#else
  (void)disp;
#endif
}

/****************************************************************************
 * Public Functions — Tile Draw Target
 ****************************************************************************/

void vk_rt_tile_target_init(FAR vk_rt_tile_target_t *t,
                            FAR uint16_t *pixels,
                            int32_t ox, int32_t oy,
                            int32_t w, int32_t h)
{
#ifdef CONFIG_CCM4211_DMA2D
  vk_dma2d_target_init(&t->hw, pixels, ox, oy, w, h);
#else
  vk_host_draw_init(&t->sw, pixels, w, ox, oy, w, h, NULL, 0);
#endif
}

vk_draw_target_t vk_rt_tile_target_draw(FAR vk_rt_tile_target_t *t,
                                         FAR vk_draw_scratch_t *scratch)
{
#ifdef CONFIG_CCM4211_DMA2D
  t->hw.draw.scratch = scratch;
  return vk_dma2d_target_draw(&t->hw);
#else
  t->sw.scratch = scratch;
  return vk_host_draw_target(&t->sw);
#endif
}
