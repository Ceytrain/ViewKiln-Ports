/* SPDX-License-Identifier: Apache-2.0
 * Optional host telemetry. No app nodes, slots or engine callbacks required.
 */
#ifndef VK_RT_DIAG_H
#define VK_RT_DIAG_H

#include <stdio.h>
#include <stdint.h>
#include <malloc.h>
#include <stdbool.h>
#include "vk_rt_port.h"

typedef struct
{
  uint32_t count;
  uint32_t peak;
  uint64_t total;
  uint64_t tick;
  uint64_t clear;
  uint64_t draw;
  uint64_t blit;
  uint64_t end;
  uint64_t hud;
  uint64_t tiles;
  uint32_t hits;
  uint32_t errors;
  uint32_t changed;
  vk_rt_counters_t ops;
} vk_rt_sample_t;

typedef struct
{
  vk_rt_sample_t sample;
  vk_draw_scratch_t scratch;
  uint32_t fps;
  bool enabled;
  bool pending;
  bool profile;
  uint32_t last_crc;
  bool software;
  bool bulk_only;
  bool verify_frames;
  bool continuous;
} vk_rt_diag_t;

static int vk_rt_report(vk_rt_diag_t *diag, char *buf, size_t size)
{
  vk_rt_sample_t s = diag->sample;
  diag->sample = (vk_rt_sample_t){0};
  unsigned n = s.count ? s.count : 1;
  int len = snprintf(buf, size, "US n=%u total=%u tick=%u draw=%u blit=%u end=%u hud=%u peak=%u tiles=%u hits=%u\n",
                  (unsigned)s.count, (unsigned)(s.total/n), (unsigned)(s.tick/n),
                  (unsigned)(s.draw/n), (unsigned)(s.blit/n), (unsigned)(s.end/n),
                  (unsigned)(s.hud/n), (unsigned)s.peak, (unsigned)s.tiles, (unsigned)s.hits);
  if (!diag->profile || len < 1 || (size_t)len >= size) return len;
  int tail = snprintf(buf + len - 1, size - len + 1,
                      " clear=%u changed=%u fill=%u fillpx=%u mask=%u copy=%u blend=%u errors=%u\n",
                      (unsigned)(s.clear/n), (unsigned)s.changed,
                      (unsigned)s.ops.fills, (unsigned)s.ops.fill_pixels,
                      (unsigned)s.ops.masks, (unsigned)s.ops.copies,
                      (unsigned)s.ops.blends, (unsigned)s.errors);
  return tail > 0 ? len - 1 + tail : -1;
}

/* Reused PFB memory has no defined backdrop. A transparent root must
 * composite onto the same black RGB565 surface as a fresh framebuffer. */
static inline void vk_rt_begin_tile(const vk_draw_target_t *draw,
                                    int x, int y, int w, int h)
{
  vk_draw_fill(draw, x, y, w, h, 0x000000ffu, 255u);
}

/* Read back a deterministic, cleared RGB565 surface without presenting or
 * advancing time. This work is kept out of all timed PFB samples. */
static uint32_t vk_rt_checksum(vk_host_t *host, vk_rt_display_t *disp,
                               uint16_t *buf, size_t capacity, bool software)
{
  uint32_t crc = UINT32_MAX;
  int w = disp->width;
  int rows = (int)(capacity / w);
  if (!rows) return 0;
  for (int y = 0; y < disp->height; y += rows)
    {
      int h = disp->height - y;
      if (h > rows) h = rows;
      size_t bytes = (size_t)w * h * sizeof(*buf);
      vk_rt_tile_target_t tile;
      vk_rt_tile_target_init(&tile, buf, 0, y, w, h);
      vk_rt_tile_profile(&tile, software, NULL);
      vk_draw_target_t draw = vk_rt_tile_target_draw(&tile, NULL);
      vk_rt_begin_tile(&draw, 0, y, w, h);
      bool ok = vk_app_render_region(&host->app, &draw, 0, y, w, h);
      vk_app_set_target(&host->app, host->draw_target);
      if (!ok || !vk_rt_tile_ok(&tile)) return 0;
      crc = vk_gui_crc32_update(crc, (const uint8_t *)buf, bytes);
    }
  return crc ^ UINT32_MAX;
}

static int vk_rt_query(vk_rt_diag_t *diag, char cmd, char *buf, size_t size,
                       vk_host_t *host, vk_rt_display_t *disp,
                       uint16_t *pixels, size_t capacity)
{
  if (cmd == 'P') return vk_rt_report(diag, buf, size);
  if (!diag->profile || !host->mounted) return 0;
  if (cmd == 'M')
    {
      unsigned blob = host->active.size;
      if (!blob || blob > host->blob_cap) return 0;
      struct mallinfo sys = mallinfo();
      return snprintf(buf, size,
                      "MEM blob=%u need=%u arena=%u cap=%u pfb=%u scratch=%u"
                      " sys_used=%u sys_peak=%u sys_total=%u hz=%u\n",
                      blob, (unsigned)vk_app_measure_ram_ex(host->active.bytes, blob, host->workspace),
                      (unsigned)host->arena_size, (unsigned)host->blob_cap,
                      (unsigned)(capacity * sizeof(*pixels)),
                      diag->scratch.data ? (unsigned)diag->scratch.capacity : 0,
                      (unsigned)sys.uordblks, (unsigned)sys.usmblks,
                      (unsigned)sys.arena, (unsigned)disp->refresh_hz);
    }
  if (cmd == 'V')
    {
      unsigned sw = vk_rt_checksum(host, disp, pixels, capacity, true);
      unsigned hw = vk_rt_checksum(host, disp, pixels, capacity, false);
      return snprintf(buf, size, "CRC sw=%08x auto=%08x\n", sw, hw);
    }
  if (cmd == 'S' || cmd == 'D' || cmd == 'B' || cmd == 'R' || cmd == 'C')
    {
      if (cmd == 'R') diag->continuous = !diag->continuous;
      else if (cmd == 'C') diag->verify_frames = !diag->verify_frames;
      else
        {
          diag->software = cmd == 'S';
          diag->bulk_only = cmd == 'B';
        }
      diag->sample = (vk_rt_sample_t){0};
      return snprintf(buf, size, "MODE sw=%u repeat=%u bulk=%u crc=%u\n",
                      (unsigned)diag->software, (unsigned)diag->continuous,
                      (unsigned)diag->bulk_only, (unsigned)diag->verify_frames);
    }
  return 0;
}

/* A tiny opaque terminal overlay. Redraw only when the counter changes
 * or a presented region intersects it. Coordinates are display-local. */
enum { VK_HUD_W = 56, VK_HUD_H = 16 };

static int vk_rt_hud(vk_rt_diag_t *diag, vk_rt_display_t *disp, uint16_t *pixels,
                     size_t capacity)
{
  static const uint16_t font[] = {
    075557,026227,071747,071717,055711,074717,074757,071111,075757,075717,
    074644,075744,074717
  };
  if (!diag->enabled || !diag->pending || disp->width < VK_HUD_W ||
      disp->height < VK_HUD_H || capacity < VK_HUD_W * VK_HUD_H) return OK;
  unsigned fps = diag->fps > 999 ? 999 : diag->fps;
  const unsigned cols[] = {fps/100, fps/10%10, fps%10, 10, 11, 12};
  for (int i = 0; i < VK_HUD_W*VK_HUD_H; i++) pixels[i] = 0x10a3;
  for (int i = 0; i < 6; i++)
    {
      if ((i == 0 && fps < 100) || (i == 1 && fps < 10)) continue;
      uint16_t bits = font[cols[i]];
      for (int k = 0; k < 15; k++)
        {
          if (!(bits & (1u << (14-k)))) continue;
          int x = 2 + i*8 + (i >= 3 ? 4 : 0) + k%3*2;
          int y = 3 + k/3*2;
          uint16_t *p = pixels + y*VK_HUD_W+x;
          p[0] = p[1] = p[VK_HUD_W] = p[VK_HUD_W+1] = i < 3 ? 0xffff : 0x6ff8;
        }
    }
  diag->pending = false;
  return vk_rt_display_present_tile(disp, pixels, 0, 0, VK_HUD_W, VK_HUD_H);
}
#endif
