/****************************************************************************
 * vk_runtime_main.c
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 * Author: Ceytrain
 *
 * Thin NuttX MCU host adapter over the platform-neutral ViewKiln vk_host
 * core: binds POSIX serial/USB-CDC transport, PFB tile presentation,
 * persistence, and optional portable data delivery.
 ****************************************************************************/

#include <nuttx/config.h>
#include <nuttx/clock.h>

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sched.h>
#include <poll.h>
#include <time.h>
#include <termios.h>

#include "viewkiln/viewkiln.h"
#include "hosts/vk_frame_wait.h"
#include "vk_nuttx_host.h"
#include "vk_rt_port.h"
#include "vk_rt_diag.h"

#define VK_RUNTIME_SERIAL    CONFIG_GRAPHICS_VK_RUNTIME_SERIAL_PATH
#define VK_RUNTIME_USB       CONFIG_GRAPHICS_VK_RUNTIME_USB_PATH
#define VK_RUNTIME_CHUNK     1024u
#define VK_RUNTIME_ANGLE     90
#define VK_RUNTIME_LOW_PRIO  50
static vk_host_cap_t         g_vk_caps[VK_HOST_CAP_MAX];
static uint32_t              g_vk_cap_count = 0u;
static void                 *g_vk_cap_user = NULL;

static vk_data_port_t *g_data;
static vk_device_catalog_t g_catalog;

void vk_nuttx_register_data(vk_data_port_t *port, vk_device_catalog_t catalog)
{
  g_data = port;
  g_catalog = catalog;
}

static bool vk_rt_bind(vk_app_t *app, void *user)
{
  (void)user;
  return !g_data || vk_data_open(g_data, app, g_catalog);
}

static void vk_rt_unbind(vk_app_t *app, void *user)
{
  (void)app;
  (void)user;
  vk_data_close(g_data);
}

void vk_nuttx_register_caps(const vk_nuttx_cap_t *caps, uint32_t count, void *user)
{
  /* Propagate invalid counts to vk_host_init so VK_INFO cannot advertise a partial table. */
  if (count > VK_HOST_CAP_MAX || (count && !caps))
    {
      g_vk_cap_count = VK_HOST_CAP_MAX + 1u;
      return;
    }
  g_vk_cap_user = user;
  g_vk_cap_count = count;
  for (uint32_t i = 0u; i < g_vk_cap_count; i++)
    {
      g_vk_caps[i].name        = caps[i].name;
      g_vk_caps[i].arg_type    = (vk_host_cap_arg_t)caps[i].arg_type;
      g_vk_caps[i].description = caps[i].description;
      g_vk_caps[i].handler     = caps[i].handler;
    }
}

/* ---------------- NuttX OS / PFB callbacks for vk_host ---------------- */

typedef struct {
  int reply_fd;
  vk_rt_diag_t diag;
} vk_nuttx_io_t;

static void vk_rt_fps(vk_app_t *app, uint32_t value, void *user)
{
  (void)app;
  vk_rt_diag_t *diag = &((vk_nuttx_io_t *)user)->diag;
  if (diag->fps != value) diag->pending = diag->enabled;
  diag->fps = value;
}

static void vk_rt_reset_stats(vk_app_t *app, void *user)
{
  (void)app;
  vk_data_activate(g_data);
  vk_rt_diag_t *diag = &((vk_nuttx_io_t *)user)->diag;
  diag->sample = (vk_rt_sample_t){0};
  diag->fps = 0;
  diag->last_crc = 0;
  diag->pending = diag->enabled;
}

static void vk_runtime_write_all(int fd, const void *buf, size_t len)
{
  const uint8_t *p = (const uint8_t *)buf;
  size_t off = 0u;
  int retries = 0;

  while (off < len)
    {
      ssize_t n = write(fd, p + off, len - off);
      if (n > 0) { off += (size_t)n; retries = 0; continue; }
      if (n < 0 && (errno == EAGAIN || errno == EINTR) && retries < 200)
        {
          retries++;
          usleep(1000);
          continue;
        }
      break;
    }
}

static void *vk_nuttx_alloc_cb(size_t align, size_t size, void *user)
{
  (void)user;
  return vk_rt_mem_alloc(align, size);
}

static void vk_nuttx_free_cb(void *ptr, void *user)
{
  (void)user;
  vk_rt_mem_free(ptr);
}

static void vk_nuttx_reply_cb(const void *data, size_t len, void *user)
{
  vk_nuttx_io_t *io = (vk_nuttx_io_t *)user;
  if (io != NULL && io->reply_fd >= 0)
    {
      vk_runtime_write_all(io->reply_fd, data, len);
    }
}

static bool vk_nuttx_persist_cb(const uint8_t *blob, uint32_t size, void *user)
{
  (void)user;
#if defined(CONFIG_GRAPHICS_VK_RUNTIME_PERSIST_PATH)
  const char *path = CONFIG_GRAPHICS_VK_RUNTIME_PERSIST_PATH;
  if (path != NULL && path[0] != '\0')
    {
      char tmp[128];
      snprintf(tmp, sizeof(tmp), "%s.tmp", path);
      int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
      if (fd < 0) return false;
      uint32_t written = 0u;
      while (written < size)
        {
          ssize_t n = write(fd, blob + written, size - written);
          if (n <= 0) { close(fd); unlink(tmp); return false; }
          written += (uint32_t)n;
        }
      close(fd);
      return rename(tmp, path) == 0;
    }
#else
  (void)blob; (void)size;
#endif
  return false;
}

static bool vk_align_rect_to_screen(const vk_gui_rect_t *in,
                                    int32_t sw, int32_t sh,
                                    uint16_t align_px,
                                    vk_gui_rect_t *out)
{
  int32_t x1 = in->x < 0 ? 0 : in->x;
  int32_t y1 = in->y < 0 ? 0 : in->y;
  int32_t x2 = in->x + in->w;
  int32_t y2 = in->y + in->h;

  if (x2 > sw) x2 = sw;
  if (y2 > sh) y2 = sh;
  if (x2 <= x1 || y2 <= y1) return false;

  if (align_px > 1u)
    {
      int32_t mask = (int32_t)align_px - 1;
      x1 &= ~mask;
      y1 &= ~mask;
      x2 = (x2 + mask) & ~mask;
      y2 = (y2 + mask) & ~mask;
      if (x2 > sw) x2 = sw & ~mask;
      if (y2 > sh) y2 = sh & ~mask;
      if (x2 <= x1 || y2 <= y1) return false;
    }

  out->x = x1; out->y = y1;
  out->w = x2 - x1; out->h = y2 - y1;
  return true;
}

static int vk_rt_render_rect_pfb(vk_app_t *app, uint16_t *pfb_buf,
                                 vk_rt_display_t *disp,
                                 const vk_gui_rect_t *rect, vk_rt_diag_t *diag,
                                 size_t capacity)
{
  if (diag->enabled && rect->x < VK_HUD_W && rect->y < VK_HUD_H)
    diag->pending = true;
  int32_t rw = rect->w;
  int32_t rh = rect->h;
  if (rw <= 0 || rh <= 0) return OK;

  int32_t min_rows = disp->align_px > 1u ? (int32_t)disp->align_px : 1;
  int32_t max_rows = (int32_t)(capacity / (uint32_t)rw);
  if (disp->align_px > 1u) max_rows &= ~((int32_t)disp->align_px - 1);
  if (max_rows < min_rows) return -ENOMEM;
  if (!diag->scratch.data) max_rows = vk_host_balance_rows(rh, max_rows, min_rows);

  uint32_t crc = UINT32_MAX;
  diag->scratch.used = diag->scratch.hits = 0;
  for (int32_t dy = 0; dy < rh; dy += max_rows)
    {
      int32_t th = rh - dy;
      if (th > max_rows) th = max_rows;
      uint64_t t0 = vk_rt_now_us();
      vk_rt_tile_target_t tile_target;
      vk_rt_tile_target_init(&tile_target, pfb_buf, rect->x, rect->y + dy, rw, th);
      if (diag->profile || diag->software)
        vk_rt_tile_profile(&tile_target, diag->software,
                           diag->profile ? &diag->sample.ops : NULL);
      vk_draw_scratch_t tail = vk_host_tile_tail(pfb_buf, capacity, (size_t)rw * th);
      vk_draw_scratch_t *scratch = rh > max_rows && diag->scratch.data ? &diag->scratch : &tail;
      vk_draw_target_t tile_draw = vk_rt_tile_target_draw(&tile_target, scratch);
      vk_rt_begin_tile(&tile_draw, rect->x, rect->y + dy, rw, th);
      uint64_t cleared = diag->profile ? vk_rt_now_us() : t0;
      if (diag->bulk_only)
        vk_rt_tile_profile(&tile_target, true, &diag->sample.ops);
      if (!vk_rt_tile_ok(&tile_target) ||
          !vk_app_render_region(app, &tile_draw, rect->x, rect->y + dy, rw, th) ||
          !vk_rt_tile_ok(&tile_target))
        {
          /* Only a fresh tile may use software after a partial write. */
          if (!vk_rt_tile_ok(&tile_target)) diag->software = true;
          return -EIO;
        }
      if (diag->verify_frames)
        crc = vk_gui_crc32_update(crc, (const uint8_t *)pfb_buf,
                                  (uint32_t)rw * th * sizeof(*pfb_buf));
      uint64_t t1 = vk_rt_now_us();
      int ret = vk_rt_display_present_tile(disp, pfb_buf,
                                           (uint16_t)rect->x, (uint16_t)(rect->y + dy),
                                           (uint16_t)rw, (uint16_t)th);
      diag->sample.clear += cleared - t0;
      diag->sample.draw += t1 - cleared;
      diag->sample.blit += vk_rt_now_us() - t1;
      diag->sample.tiles++;
      diag->sample.hits += diag->scratch.hits;
      diag->scratch.hits = 0;
      if (ret < 0) return ret;
    }
  if (diag->verify_frames && diag->last_crc != crc)
    {
      diag->sample.changed++;
      diag->last_crc = crc;
    }
  return OK;
}

static int vk_runtime_console_raw(int fd, struct termios *saved)
{
  struct termios raw;
  if (tcgetattr(fd, saved) != 0) return -1;
  raw = *saved;
  raw.c_iflag &= ~(ICRNL | IXON);
  raw.c_oflag &= ~(OPOST);
  raw.c_lflag &= ~(ECHO | ICANON | ISIG | IEXTEN);
  raw.c_cc[VMIN]  = 0;
  raw.c_cc[VTIME] = 0;
  return tcsetattr(fd, TCSANOW, &raw);
}

/* Wait on the current receiver only while it owns a partial message.
 * A disconnected USB endpoint may report HUP continuously. On HUP or
 * unsupported poll, sleep to the original deadline instead of spinning. */
static void vk_runtime_wait(int rx, int serial, int usb, bool timed)
{
  struct timespec end;
  bool clock_ok = clock_gettime(CLOCK_MONOTONIC, &end) == 0;
  if (clock_ok)
    {
      end.tv_nsec += 1000000L;
      if (end.tv_nsec >= 1000000000L)
        {
          end.tv_nsec -= 1000000000L;
          end.tv_sec++;
        }
    }

  /* A relative timeout can add an extra tick on NuttX. For an imminent
   * timer or active timeline use the absolute clock directly. */
  if (!timed)
    {
      struct pollfd fds[2] =
        {
          { .fd = rx >= 0 ? rx : serial, .events = POLLIN },
          { .fd = usb, .events = POLLIN }
        };
      int count = rx < 0 && usb >= 0 ? 2 : 1;
      int ret = poll(fds, count, 1);
      if (!ret || (ret < 0 && errno == EINTR)) return;
      for (int i = 0; i < count; i++)
        if (fds[i].revents & POLLIN) return;
    }
  if (clock_ok)
    {
      int ret = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &end, NULL);
      if (!ret || ret == EINTR) return;
    }
  usleep(1000);
}

/* ---------------- Main NuttX entry ---------------- */

#ifdef CONFIG_CCM4211_DMA2D
#  include <arch/chip/dma2d.h>
#  ifdef CCM4211_DMA2D_HAS_A8_BLEND
#    include "vk_dma2d_bench.h"
#  endif
#endif

int main(int argc, FAR char *argv[])
{
  struct termios saved, usb_saved;
  struct sched_param sparam;
  vk_rt_display_t disp;
  vk_rt_tile_target_t base_target;
  vk_draw_target_t draw;
  vk_host_t host;
  vk_nuttx_io_t io = { .reply_fd = -1 };
  uint16_t *pfb_buf = NULL;
  uint8_t *blob = NULL;
  bool usb_raw_ok = false;
  uint32_t last_ms = 0u;
#ifdef CCM4211_DMA2D_HAS_A8_BLEND
  if (argc == 2 && strcmp(argv[1], "--bench") == 0)
    {
      return vk_dma2d_bench();
    }
#endif

  int angle = (argc > 1) ? atoi(argv[1]) : VK_RUNTIME_ANGLE;
  int serfd, usbfd = -1, rx_fd = -1;
  int result = EXIT_FAILURE;
  size_t capacity = VK_RT_PFB_PX;
  size_t blob_cap = VK_RT_BLOB_CAP;
  bool full_buffer = false;
  bool tile_cache = false;
  for (int i = 2; i < argc; i++)
    {
      if (strcmp(argv[i], "--fps") == 0) io.diag.enabled = true;
      else if (strcmp(argv[i], "--profile") == 0) io.diag.profile = true;
      else if (strcmp(argv[i], "--tile-cache") == 0) tile_cache = true;
      else if (strcmp(argv[i], "--full-buffer") == 0) full_buffer = true;
      else if (strcmp(argv[i], "--blob-kb") == 0 && i + 1 < argc)
        {
          char *end;
          const char *arg = argv[++i];
          unsigned long kb = strtoul(arg, &end, 10);
          if (*arg < '0' || *arg > '9' || *end || !kb || kb > UINT32_MAX / 1024u)
            return EXIT_FAILURE;
          blob_cap = (size_t)kb * 1024u;
        }
      else return EXIT_FAILURE;
    }

  memset(&sparam, 0, sizeof(sparam));
  sparam.sched_priority = VK_RUNTIME_LOW_PRIO;
  (void)sched_setparam(0, &sparam);

  if (vk_rt_display_open(&disp, angle) < 0)
    {
      fprintf(stderr, "vk_runtime: display open failed: %d\n", errno);
      return EXIT_FAILURE;
    }

  serfd = open(VK_RUNTIME_SERIAL, O_RDWR | O_NONBLOCK);
  if (serfd < 0 || vk_runtime_console_raw(serfd, &saved) != 0)
    {
      fprintf(stderr, "vk_runtime: serial init failed: %d\n", errno);
      if (serfd >= 0) close(serfd);
      vk_rt_display_close(&disp);
      return EXIT_FAILURE;
    }
  io.reply_fd = serfd;

#ifdef CONFIG_CDCACM
  if (VK_RUNTIME_USB[0] && strcmp(VK_RUNTIME_USB, VK_RUNTIME_SERIAL) != 0)
    usbfd = open(VK_RUNTIME_USB, O_RDWR | O_NONBLOCK);
  if (usbfd >= 0)
    {
      if (vk_runtime_console_raw(usbfd, &usb_saved) == 0) usb_raw_ok = true;
      else { close(usbfd); usbfd = -1; }
    }
#endif

  if (full_buffer) capacity = (size_t)disp.width * disp.height;
  pfb_buf = (uint16_t *)vk_rt_mem_alloc(64, capacity * sizeof(*pfb_buf));
  blob    = (uint8_t *)vk_rt_mem_alloc(64, blob_cap);
  if (pfb_buf == NULL || blob == NULL)
    {
      fprintf(stderr, "vk_runtime: buffer alloc failed\n");
      goto release_buffers;
    }

  if (tile_cache && !full_buffer)
    {
      io.diag.scratch.capacity = 32u * 1024u;
      io.diag.scratch.data = vk_rt_mem_alloc(64, io.diag.scratch.capacity);
      if (!io.diag.scratch.data)
        fprintf(stderr, "vk_runtime: tile cache unavailable, streaming\n");
    }

  printf("vk_runtime: angle=%d %ux%u prio=%d %s=%uKB hmr=%s\n", angle,
         (unsigned)disp.width, (unsigned)disp.height, (int)VK_RUNTIME_LOW_PRIO,
         disp.backend_name, (unsigned)(capacity * sizeof(*pfb_buf) / 1024u),
         VK_RUNTIME_SERIAL);

  vk_rt_tile_target_init(&base_target, pfb_buf, 0, 0,
                         (int32_t)disp.width, (int32_t)(capacity / disp.width));
  draw = vk_rt_tile_target_draw(&base_target, NULL);

  bool can_persist = false;
#if defined(CONFIG_GRAPHICS_VK_RUNTIME_PERSIST_PATH)
  can_persist = (CONFIG_GRAPHICS_VK_RUNTIME_PERSIST_PATH[0] != '\0');
#endif

  const vk_host_config_t hcfg = {
    .info = {
      .chip             = "nuttx",
      .width            = (int32_t)disp.width,
      .height           = (int32_t)disp.height,
      .color_format     = "rgb565",
      .arena_bytes      = (uint32_t)VK_RT_ARENA_MIN,
      .max_bundle_bytes = (uint32_t)blob_cap,
      .startup          = can_persist ? "custom" : "wait_transport",
      .partition        = "",
      .partition_bytes  = 0u,
      .can_persist      = can_persist,
      .transport        = (usbfd >= 0) ? "usb+serial" : "serial",
#ifdef CONFIG_GRAPHICS_VK_RUNTIME_DEV_MODE
      .dev_mode         = true,
#endif
    },
    .ops = {
      .alloc       = vk_nuttx_alloc_cb,
      .free        = vk_nuttx_free_cb,
      .write_reply = vk_nuttx_reply_cb,
      .persist     = vk_nuttx_persist_cb,
      .on_fps      = vk_rt_fps,
      .on_mounted  = vk_rt_reset_stats,
      .bind        = vk_rt_bind,
      .unbind      = vk_rt_unbind,
    },
    .user        = &io,
    .blob_buf    = blob,
    .blob_cap    = (uint32_t)blob_cap,
    .arena_min   = VK_RT_ARENA_MIN,
    .draw_target = &draw,
    .catalog     = g_catalog,
    .caps        = g_vk_caps,
    .cap_count   = g_vk_cap_count,
    .cap_user    = g_vk_cap_user,
  };
  vk_host_init(&host, &hcfg);
  result = EXIT_SUCCESS;

  for (;;)
    {
      uint8_t chunk[VK_RUNTIME_CHUNK];
      int ch_fds[2];
      int ch_count = 0;
      bool exit_req = false;

      if (rx_fd >= 0)
        {
          ch_fds[ch_count++] = rx_fd;
        }
      else
        {
          if (usbfd >= 0) ch_fds[ch_count++] = usbfd;
          ch_fds[ch_count++] = serfd;
        }

      for (int ci = 0; ci < ch_count && !exit_req; ci++)
        {
          if (host.pending.bytes || (rx_fd >= 0 && ch_fds[ci] != rx_fd)) break;
          int fd = ch_fds[ci];
          for (int burst = 0; burst < 64; burst++)
            {
              ssize_t n = read(fd, chunk, sizeof(chunk));
              if (n <= 0)
                {
                  if (n < 0 && errno != EAGAIN && errno != EINTR)
                    {
                      if (fd == serfd) exit_req = true;
                      else if (fd == rx_fd)
                        {
                          vk_host_cancel_rx(&host);
                          rx_fd = -1;
                        }
                    }
                  break;
                }
              if (!vk_hmr_busy(&host.hmr) && !host.sim_active && n == 1)
                {
                  char report[320];
                  int len = vk_rt_query(&io.diag, chunk[0], report, sizeof(report),
                                        &host, &disp, pfb_buf, capacity);
                  if (len > 0 && len < (int)sizeof(report))
                    vk_runtime_write_all(fd, report, (size_t)len);
                  if (len != 0) continue;
                }
              io.reply_fd = fd;
              rx_fd = fd;
              if (vk_host_feed(&host, chunk, (size_t)n, vk_rt_now_ms(&last_ms))
                  == VK_HOST_FEED_EXIT)
                {
                  exit_req = true;
                  break;
                }
              if (!vk_hmr_busy(&host.hmr) && !host.sim_active) rx_fd = -1;
              if (host.pending.bytes) break;
            }
        }

      if (exit_req) break;

      uint32_t now = vk_rt_now_ms(&last_ms);
      (void)vk_host_service(&host, now);
      if (rx_fd >= 0)
        {
          if (vk_hmr_busy(&host.hmr))
            {
              vk_runtime_wait(rx_fd, serfd, usbfd, false);
              continue;
            }
          if (!host.sim_active) rx_fd = -1;
        }

      if (!host.mounted)
        {
          vk_runtime_wait(rx_fd, serfd, usbfd, false);
          continue;
        }

      uint64_t start = vk_rt_now_us();
      vk_app_step_t step = vk_app_step(&host.app, now, g_data ? vk_data_update : NULL, g_data);
      if (g_data && !g_data->ok) { printf("vk_runtime: device update failed\n"); break; }
      bool full_dirty = io.diag.continuous || host.dirty || vk_app_repaint_is_full(&host.app);
      uint32_t dirty_n = full_dirty ? 0u : vk_app_repaint_count(&host.app);

      if (full_dirty || step.dirty)
        {
          vk_rt_sample_t *stats = &io.diag.sample;
          stats->tick += vk_rt_now_us() - start;
          int32_t sw = (int32_t)disp.width;
          int32_t sh = (int32_t)disp.height;
          int blit_ret = OK;
          uint32_t drawn_rects = 0u;
          uint32_t drawn_px = 0u;

          if (full_dirty)
            {
              const vk_gui_rect_t full = { 0, 0, sw, sh };
              drawn_rects = 1u;
              drawn_px = (uint32_t)(sw * sh);
              blit_ret = vk_rt_render_rect_pfb(&host.app, pfb_buf, &disp, &full, &io.diag, capacity);
            }
          else
            {
              for (uint32_t i = 0u; i < dirty_n; i++)
                {
                  vk_gui_rect_t raw_rect, r;
                  if (vk_app_repaint_get(&host.app, i, &raw_rect) &&
                      vk_align_rect_to_screen(&raw_rect, sw, sh, disp.align_px, &r))
                    {
                      blit_ret = vk_rt_render_rect_pfb(&host.app, pfb_buf, &disp, &r, &io.diag, capacity);
                      if (blit_ret != OK) break;
                      drawn_rects++;
                      drawn_px += (uint32_t)r.w * (uint32_t)r.h;
                    }
                }
            }

          uint64_t post = vk_rt_now_us();
          if (blit_ret == OK && io.diag.pending)
            blit_ret = vk_rt_hud(&io.diag, &disp, pfb_buf, capacity);
          uint64_t commit = vk_rt_now_us();
          stats->hud += commit - post;
          if (blit_ret == OK) vk_rt_display_end_frame(&disp);
          vk_app_set_target(&host.app, &draw);
          /* Accounting clears host.dirty and counts a presented frame. */
          if (blit_ret == OK)
            {
              vk_app_repaint_clear(&host.app);
              vk_host_account_frame(&host, full_dirty, drawn_rects, drawn_px, OK);
            }
          else
            {
              vk_host_account_frame(&host, full_dirty, drawn_rects, drawn_px, blit_ret);
            }
          uint64_t done = vk_rt_now_us();
          uint32_t elapsed = (uint32_t)(done - start);
          stats->end += done - commit;
          stats->total += elapsed;
          stats->count++;
          if (blit_ret != OK) stats->errors++;
          if (elapsed > stats->peak) stats->peak = elapsed;
          if (blit_ret != OK) usleep(10000);
          else sched_yield();
        }
      else
        {
          uint32_t ms = vk_host_wait_ms(&host.app, now, vk_rt_now_ms(&last_ms),
                                        step.active ? 1u : UINT32_MAX);
          if (ms) vk_runtime_wait(rx_fd, serfd, usbfd, ms <= (USEC_PER_TICK + 999u) / 1000u);
          else sched_yield();
        }
    }

  vk_host_deinit(&host);
release_buffers:
  if (io.diag.scratch.data) vk_rt_mem_free(io.diag.scratch.data);
  vk_rt_mem_free(blob);
  vk_rt_mem_free(pfb_buf);
  if (usbfd >= 0)
    {
      if (usb_raw_ok) tcsetattr(usbfd, TCSANOW, &usb_saved);
      close(usbfd);
    }
  tcsetattr(serfd, TCSANOW, &saved);
  close(serfd);
  vk_rt_display_close(&disp);
  printf("vk_runtime: stopped\n");
  return result;
}
