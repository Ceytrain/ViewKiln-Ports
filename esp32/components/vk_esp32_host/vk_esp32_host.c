/* ViewKiln ESP-IDF Turnkey Device Runtime (`VKDP1`) Implementation */
#include "vk_esp32_host.h"
#include "hosts/vk_draw_dispatch.h"
#include "hosts/vk_frame_wait.h"

#include <stdio.h>
#include <string.h>
#if VK_ENABLE_HMR
#include "esp_random.h"
#include "driver/uart.h"
#include "driver/usb_serial_jtag.h"
#endif
#include "esp_async_memcpy.h"
#include "esp_attr.h"
#include "esp_memory_utils.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#if defined(CONFIG_IDF_TARGET_ESP32S3)
#include "viewkiln/backend/vk_backend_esp32s3_pie.h"
#endif

static const char *TAG = "vk_host";

/* Offline embedded-only builds can supply the compiler's matching IDs.
 * Partition, transport and user-extended builds keep their own ceiling. */
#if defined(VK_EMBEDDED_IDS) && !VK_ENABLE_HMR
#include VK_EMBEDDED_IDS
#if defined(UI_HOST_BACKDROP) && UI_HOST_BACKDROP
#if !UI_BACKDROP_SCRATCH_PIXELS || UI_BACKDROP_SCRATCH_PIXELS > SIZE_MAX / 2 || UI_BACKDROP_LAYER_PIXELS > SIZE_MAX / 3 || UI_BACKDROP_FRAME_PIXELS != UI_WIDTH * 1ULL * UI_HEIGHT
#error "Regenerate a valid backdrop plan with vk build --format c"
#endif
#define VK_FIXED_BACKDROP 1
#endif
#ifndef VK_ESP32_ARENA_U64
#define VK_ESP32_ARENA_U64 ((UI_WORKSPACE_XTENSA32_BYTES + 7u) / 8u)
#endif
#define VK_ALLOCATE_LAYERS UI_HOST_LAYERS
#else
#define VK_ALLOCATE_LAYERS 1
#endif

#ifndef VK_FIXED_BACKDROP
#define VK_FIXED_BACKDROP 0
#endif
#ifndef VK_ESP32_ARENA_U64
#define VK_ESP32_ARENA_U64 VK_ESP32_DEFAULT_ARENA_U64 /* 48 KB static zero-heap workspace in internal SRAM */
#endif

#define VK_TILE_MAX_PIXELS (65536u) /* 128 KB Internal-SRAM: 1x128KB partial / 2x64KB GDMA full */
#define VK_GDMA_HALF_PX    (32768u) /* 64 KB per Ping-Pong half */
#define VK_PERSIST_MAGIC   (0x46504B56u) /* "VKPF" little-endian */
#define VK_PERSIST_VERSION (1u)
#define VK_EXT_ASSETS_MAGIC   (0x53414B56u) /* "VKAS" little-endian */
#define VK_EXT_ASSETS_VERSION (1u)
#define VK_ESP32_MAX_EXT_ASSETS (32u)

typedef struct {
    uint32_t id;
    uint32_t flags;
    uint32_t size;
    uint32_t crc32;
    uint8_t *data;
    bool     used;
} vk_ext_asset_slot_t;

static vk_ext_asset_slot_t s_ext_assets[VK_ESP32_MAX_EXT_ASSETS];

static const uint8_t *ext_asset_resolve(void *user, uint32_t asset_id,
                                        uint32_t expected_size, uint32_t *out_size)
{
    (void)user;
    for (uint32_t i = 0u; i < VK_ESP32_MAX_EXT_ASSETS; i++) {
        if (s_ext_assets[i].used && s_ext_assets[i].id == asset_id &&
            s_ext_assets[i].data != NULL && s_ext_assets[i].size >= expected_size) {
            if (out_size != NULL) *out_size = s_ext_assets[i].size;
            return s_ext_assets[i].data;
        }
    }
    return NULL;
}

static const vk_resource_provider_t s_ext_provider = {
    .resolve = ext_asset_resolve,
    .user    = NULL,
};

#if VK_ENABLE_HMR
static bool s_ext_assets_persist_needed;

static bool ext_asset_upsert(uint32_t id, uint32_t flags, const uint8_t *payload, uint32_t size)
{
    if (id == 0u || (size > 0u && payload == NULL)) return false;
    int target = -1;
    for (uint32_t i = 0u; i < VK_ESP32_MAX_EXT_ASSETS; i++) {
        if (s_ext_assets[i].used && s_ext_assets[i].id == id) {
            target = (int)i;
            break;
        }
        if (!s_ext_assets[i].used && target < 0) target = (int)i;
    }
    if (target < 0) return false;
    uint8_t *buf = (uint8_t *)heap_caps_malloc(size > 0u ? size : 4u,
                                               MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) return false;
    if (size > 0u) memcpy(buf, payload, size);
    uint8_t *old = s_ext_assets[target].data;
    s_ext_assets[target].id    = id;
    s_ext_assets[target].flags = flags;
    s_ext_assets[target].size  = size;
    s_ext_assets[target].crc32 = vk_gui_crc32(buf, size);
    s_ext_assets[target].data  = buf;
    s_ext_assets[target].used  = true;
    if (old != NULL) heap_caps_free(old);
    return true;
}
#endif

static const esp_partition_t *find_ext_assets_partition(void)
{
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "vk_assets");
}

static void ext_assets_load_from_partition(void)
{
    const esp_partition_t *part = find_ext_assets_partition();
    if (part == NULL) return;
    uint32_t hdr[4] = {0};
    if (esp_partition_read(part, 0, hdr, sizeof(hdr)) != ESP_OK) return;
    if (hdr[0] != VK_EXT_ASSETS_MAGIC || hdr[1] != VK_EXT_ASSETS_VERSION ||
        hdr[2] == 0u || hdr[2] > VK_ESP32_MAX_EXT_ASSETS) {
        return;
    }
    uint32_t count = hdr[2];
    size_t off = sizeof(hdr);
    for (uint32_t i = 0u; i < count; i++) {
        uint32_t rec[4] = {0};
        if (off + sizeof(rec) > part->size) break;
        if (esp_partition_read(part, off, rec, sizeof(rec)) != ESP_OK) break;
        off += sizeof(rec);
        uint32_t id = rec[0], flags = rec[1], sz = rec[2], expect_crc = rec[3];
        if (id == 0u || sz == 0u || off + sz > part->size) break;
        uint8_t *buf = (uint8_t *)heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (buf == NULL) break;
        if (esp_partition_read(part, off, buf, sz) != ESP_OK ||
            vk_gui_crc32(buf, sz) != expect_crc) {
            heap_caps_free(buf);
            break;
        }
        off += (sz + 3u) & ~3u;
        s_ext_assets[i].id    = id;
        s_ext_assets[i].flags = flags;
        s_ext_assets[i].size  = sz;
        s_ext_assets[i].crc32 = expect_crc;
        s_ext_assets[i].data  = buf;
        s_ext_assets[i].used  = true;
    }
    ESP_LOGI(TAG, "Loaded %u persisted external asset(s) from vk_assets partition", (unsigned)count);
}

#if VK_ENABLE_HMR
static bool ext_assets_save_to_partition(void)
{
    const esp_partition_t *part = find_ext_assets_partition();
    if (part == NULL) return false;
    uint32_t count = 0u;
    size_t total = 16u;
    for (uint32_t i = 0u; i < VK_ESP32_MAX_EXT_ASSETS; i++) {
        if (!s_ext_assets[i].used || s_ext_assets[i].data == NULL) continue;
        count++;
        total += 16u + ((s_ext_assets[i].size + 3u) & ~3u);
    }
    if (total > part->size) {
        ESP_LOGW(TAG, "vk_assets partition too small (%u > %u)", (unsigned)total, (unsigned)part->size);
        return false;
    }
    size_t erase_sz = (total + 4095u) & ~4095u;
    if (erase_sz > part->size) erase_sz = part->size;
    if (esp_partition_erase_range(part, 0, erase_sz) != ESP_OK) return false;

    size_t off = 16u;
    for (uint32_t i = 0u; i < VK_ESP32_MAX_EXT_ASSETS; i++) {
        if (!s_ext_assets[i].used || s_ext_assets[i].data == NULL) continue;
        uint32_t rec[4] = {
            s_ext_assets[i].id, s_ext_assets[i].flags,
            s_ext_assets[i].size, s_ext_assets[i].crc32
        };
        if (esp_partition_write(part, off, rec, sizeof(rec)) != ESP_OK) return false;
        off += sizeof(rec);
        if (esp_partition_write(part, off, s_ext_assets[i].data, s_ext_assets[i].size) != ESP_OK) return false;
        off += (s_ext_assets[i].size + 3u) & ~3u;
    }
    uint32_t hdr[4] = { VK_EXT_ASSETS_MAGIC, VK_EXT_ASSETS_VERSION, count, (uint32_t)total };
    return esp_partition_write(part, 0, hdr, sizeof(hdr)) == ESP_OK;
}
#endif

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint32_t payload_sz;
    uint32_t crc32;
} vk_persist_header_t;

static uint64_t s_vk_arena[VK_ESP32_ARENA_U64];
/* Zero-filled internal BSS. Enable DMA only after checking actual placement. */
#if VK_FIXED_BACKDROP
static vk_backend_blur_surface_t s_backdrop = {
    .width = UI_WIDTH, .height = UI_HEIGHT, .stride = UI_WIDTH,
    .scratch_pixels = UI_BACKDROP_SCRATCH_PIXELS
};
#define VK_TILE_BYTES 0u
#else
static WORD_ALIGNED_ATTR uint16_t s_sram_tile[VK_TILE_MAX_PIXELS];
#define VK_TILE_BYTES sizeof(s_sram_tile)
#endif
#define VK_ESP32_FAST_LAYER_PIXELS (64u * 64u)   /* 12 KB internal SRAM fast scratchpad */
#if VK_FIXED_BACKDROP
#define VK_ESP32_LAYER_MAX_PIXELS UI_BACKDROP_LAYER_PIXELS
#else
#define VK_ESP32_LAYER_MAX_PIXELS  (480u * 320u) /* 460 KB PSRAM fallback layer */
#endif
static vk_backend_layer_surface_t s_fast_layer_surface = { NULL, NULL, 0u };
static vk_backend_layer_surface_t s_layer_surface = { NULL, NULL, 0u };
static vk_backend_effects_t s_effects = { 0 };
static vk_app_t s_vk_app;
static vk_esp32_host_config_t s_cfg;
static bool s_started = false;
static bool s_using_boot_bundle = true;
static uint32_t s_cap_hashes[VK_HOST_CAP_MAX];
static uint32_t s_cap_count = 0u;
static uint32_t s_last_fps = 0u;

/* Pending in-place reload request (e.g. Light/Dark theme switch) */
static portMUX_TYPE s_reload_lock = portMUX_INITIALIZER_UNLOCKED;
static const uint8_t *s_reload_blob = NULL;
static uint32_t s_reload_size = 0u;
static bool s_reload_preserve_screen = true;

/* The queue / published frame / reload slot owns the data. A notification
 * only interrupts the private UI task's wait, including just before sleep. */
#if configUSE_TASK_NOTIFICATIONS
static TaskHandle_t s_ui_task;
#endif

static void ui_wake(void)
{
#if configUSE_TASK_NOTIFICATIONS
    TaskHandle_t ui = __atomic_load_n(&s_ui_task, __ATOMIC_ACQUIRE);
    if (ui) xTaskNotifyGive(ui);
#endif
}

static void ui_wait(uint32_t ms)
{
    TickType_t ticks = pdMS_TO_TICKS(ms);
#if configUSE_TASK_NOTIFICATIONS
    (void)ulTaskNotifyTake(pdTRUE, ticks ? ticks : 1);
#else
    vTaskDelay(ticks ? ticks : 1);
#endif
}

#if VK_ENABLE_HMR && VK_DEV_MODE
static QueueHandle_t s_dev_touch;
#endif

static bool bind_page_data(void)
{
#if VK_ENABLE_HMR && VK_DEV_MODE
    if (s_dev_touch) xQueueReset(s_dev_touch);
#endif
    if (!s_cfg.data || vk_data_open(s_cfg.data, &s_vk_app, s_cfg.catalog)) return true;
    ESP_LOGE(TAG, "Device binding rejected");
    return false;
}

static void update_page(vk_app_t *app, uint32_t now, void *user)
{
    if (s_cfg.data) {
        vk_data_update(app, now, s_cfg.data);
        if (!s_cfg.data->ok) ESP_LOGE(TAG, "Device update failed");
    }
    if (s_cfg.on_tick) s_cfg.on_tick(app, now, user);
}

#if !VK_FIXED_BACKDROP
/* GDMA async memcpy state */
static async_memcpy_handle_t s_gdma_mcp = NULL;
static SemaphoreHandle_t s_gdma_done_sem[2] = { NULL, NULL };
static bool s_gdma_busy[2] = { false, false };
static uint8_t s_tile_idx = 0u;
#endif

/* Bundle buffers & optional HMR transport state */
static uint8_t *s_rx_buf[2] = { NULL, NULL };
static uint32_t s_rx_cap = 0u;
static vk_host_image_t s_active;
#if VK_ENABLE_HMR
static vk_hmr_t s_hmr;
/* RX owns s_hmr until it publishes a complete frame. UI owns it until
 * binding, first presentation, optional save and any recovery have finished. */
static uint32_t s_rx_frame_ready;
static volatile bool s_telem_stream = false;
static bool s_transport_ready = false;

/* Active transport ops */
static vk_esp32_transport_ops_t s_transport_ops = { NULL, NULL };
static void *s_transport_self = NULL;
#endif

/* Profiler counters */
static uint64_t s_prof_vsync_us = 0;
static uint64_t s_prof_render_us = 0;
static uint64_t s_prof_memcpy_us = 0;
static vk_gui_rect_t s_prof_last_rr = { 0, 0, 0, 0 };

/* ---------------- Internal-SRAM Dirty-Tile Draw Target ---------------- */

typedef struct {
    vk_fb_target_t fb;
    vk_draw_target_t inner;
    vk_draw_scratch_t tail;
    int32_t ox;
    int32_t oy;
} vk_sram_tile_t;

static vk_draw_scratch_t *tile_scratch(void *self)
{
    return &((vk_sram_tile_t *)self)->tail;
}

static void tile_blit_rgb565(void *self, int32_t x, int32_t y,
                            const uint8_t *src, int32_t w, int32_t h, int32_t stride,
                            uint8_t opa)
{
    vk_sram_tile_t *t = (vk_sram_tile_t *)self;
    vk_draw_blit_rgb565(&t->inner, x - t->ox, y - t->oy, src, w, h, stride, opa);
}

static void tile_fill(void *self, int32_t x, int32_t y, int32_t w, int32_t h,
                      uint32_t rgba, uint8_t opa)
{
    vk_sram_tile_t *t = (vk_sram_tile_t *)self;
    t->inner.ops->fill(t->inner.self, x - t->ox, y - t->oy, w, h, rgba, opa);
}

static void tile_blit_a8(void *self, int32_t dx, int32_t dy,
                         const uint8_t *mask, int32_t mw, int32_t mh, int32_t stride,
                         uint32_t rgba, uint8_t opa)
{
    vk_sram_tile_t *t = (vk_sram_tile_t *)self;
    t->inner.ops->blit_a8(t->inner.self, dx - t->ox, dy - t->oy, mask, mw, mh, stride, rgba, opa);
}

static void tile_blit_rgba(void *self, int32_t dx, int32_t dy,
                           const uint8_t *src, int32_t w, int32_t h, int32_t stride,
                           uint8_t opa)
{
    vk_sram_tile_t *t = (vk_sram_tile_t *)self;
    t->inner.ops->blit_rgba(t->inner.self, dx - t->ox, dy - t->oy, src, w, h, stride, opa);
}

static void tile_set_clip(void *self, int32_t x, int32_t y, int32_t w, int32_t h)
{
    vk_sram_tile_t *t = (vk_sram_tile_t *)self;
    t->inner.ops->set_clip(t->inner.self, x - t->ox, y - t->oy, w, h);
}

static void tile_clip_reset(void *self)
{
    vk_sram_tile_t *t = (vk_sram_tile_t *)self;
    t->inner.ops->clip_reset(t->inner.self);
}

static void tile_rgb565a8(void *self, int32_t x, int32_t y, const uint8_t *rgb, int32_t rs,
                          const uint8_t *alpha, int32_t as, int32_t w, int32_t h, uint8_t opacity)
{
    vk_sram_tile_t *t = self;
    vk_draw_blit_rgb565a8(&t->inner, x-t->ox, y-t->oy, rgb, rs, alpha, as, w, h, opacity);
}

static const vk_draw_ops_t s_tile_ops = {
    .fill       = tile_fill,
    .blit_a8    = tile_blit_a8,
    .blit_rgba  = tile_blit_rgba,
    .blit_rgb565 = tile_blit_rgb565,
    .scratch    = tile_scratch,
    .blit_rgb565a8 = tile_rgb565a8,
    .set_clip   = tile_set_clip,
    .clip_reset = tile_clip_reset,
};

static inline vk_draw_target_t make_inner_target(vk_fb_target_t *fb)
{
#if defined(CONFIG_IDF_TARGET_ESP32S3)
    return vk_esp32s3_pie_target_draw(fb);
#else
    return vk_fb_target_draw(fb);
#endif
}

/* The single-page GDMA path and the two-page path never run together.
 * Reuse the tile as bounded damage storage plus optional prepaint space. */
static bool init_pages(vk_host_pages_t *pages, const vk_esp32_display_t *d)
{
#if VK_FIXED_BACKDROP
    vk_host_memory_t work = {0};
#else
    vk_host_memory_t work = {(uint8_t *)s_sram_tile, sizeof(s_sram_tile)};
#endif
    return vk_host_pages_init(pages, d->flip, d->fb, d->width, d->height, work);
}

static bool page_wait(void *user)
{
    int64_t start = esp_timer_get_time();
    bool ok = s_cfg.display.flip->wait(user);
    s_prof_vsync_us += esp_timer_get_time() - start;
    return ok;
}

static bool paint_page(void *user, uint16_t *dst, vk_gui_rect_t r, bool local)
{
    vk_app_t *app = user;
    int64_t start = esp_timer_get_time();
#if VK_FIXED_BACKDROP
    if (local || r.x || r.y || r.w != UI_WIDTH || r.h != UI_HEIGHT) return false;
    s_backdrop.pixels = dst;
    memset(dst, 0, UI_BACKDROP_FRAME_PIXELS * sizeof(*dst));
#endif
    vk_sram_tile_t tile = {0};
    vk_fb_target_init(&tile.fb, dst, local ? r.w : s_cfg.display.width,
                      local ? r.h : s_cfg.display.height);
    tile.inner = make_inner_target(&tile.fb);
    tile.ox = r.x;
    tile.oy = r.y;
    vk_draw_target_t target = local ? (vk_draw_target_t){.ops=&s_tile_ops, .self=&tile} : tile.inner;
    bool ok = vk_app_render_region(app, &target, r.x, r.y, r.w, r.h);
    vk_app_set_target(app, NULL);
    s_prof_render_us += esp_timer_get_time() - start;
    s_prof_last_rr = r;
    return ok;
}

/* ---------------- Adaptive GDMA Async Memcpy ---------------- */

#if !VK_FIXED_BACKDROP
static bool IRAM_ATTR gdma_mcp_done_cb(async_memcpy_handle_t mcp_hdl,
                                       async_memcpy_event_t *event, void *cb_args)
{
    (void)mcp_hdl;
    (void)event;
    SemaphoreHandle_t sem = (SemaphoreHandle_t)cb_args;
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(sem, &woken);
    return woken == pdTRUE;
}

static void gdma_mcp_init(void)
{
    s_gdma_done_sem[0] = xSemaphoreCreateBinary();
    s_gdma_done_sem[1] = xSemaphoreCreateBinary();
    if (s_gdma_done_sem[0] == NULL || s_gdma_done_sem[1] == NULL) return;
    async_memcpy_config_t cfg = ASYNC_MEMCPY_DEFAULT_CONFIG();
    cfg.backlog = 4;
    cfg.dma_burst_size = 64;
    if (esp_ptr_dma_capable(s_sram_tile) && esp_async_memcpy_install_gdma_ahb(&cfg, &s_gdma_mcp) == ESP_OK) {
        ESP_LOGI(TAG, "GDMA esp_async_memcpy Ping-Pong (64B burst) READY");
    } else {
        s_gdma_mcp = NULL;
    }
}

static inline void gdma_wait_slot(uint8_t slot)
{
    if (s_gdma_busy[slot]) {
        xSemaphoreTake(s_gdma_done_sem[slot], portMAX_DELAY);
        s_gdma_busy[slot] = false;
    }
}

#else
static inline void gdma_wait_slot(uint8_t slot) { (void)slot; }
#endif

/* Damage uses scene coordinates. An animation may move completely outside
 * the panel. Skip those rectangles before deciding which tile waits for VSYNC. */
static bool visible_damage(uint32_t index, vk_gui_rect_t *r)
{
    if (!vk_app_repaint_get(&s_vk_app, index, r) || r->w <= 0 || r->h <= 0) return false;
    if (r->x < 0) { r->w += r->x; r->x = 0; }
    if (r->y < 0) { r->h += r->y; r->y = 0; }
    if (r->w > s_cfg.display.width - r->x) r->w = s_cfg.display.width - r->x;
    if (r->h > s_cfg.display.height - r->y) r->h = s_cfg.display.height - r->y;
    return r->w > 0 && r->h > 0;
}

/* A non-NULL wait result requests one bounded display wait. The BSP's
 * void callback cannot distinguish a scan event from a timeout. */
static bool render_rect_via_sram(int32_t rx, int32_t ry, int32_t rw, int32_t rh, bool *waited)
{
    int32_t sw = s_cfg.display.width;
    int32_t sh = s_cfg.display.height;
    uint16_t *psram_fb = s_cfg.display.fb;
    if (psram_fb == NULL || sw <= 0 || sh <= 0) return false;

    if (rx < 0 || ry < 0 || rw <= 0 || rh <= 0 || rw > sw - rx || rh > sh - ry) return false;

#if VK_FIXED_BACKDROP
    if (waited && s_cfg.display.wait_vsync) {
        s_cfg.display.wait_vsync();
        *waited = true;
    }
    return paint_page(&s_vk_app, psram_fb, (vk_gui_rect_t){rx, ry, rw, rh}, false);
#else
    bool use_gdma = (s_gdma_mcp != NULL && rx == 0 && rw == sw);
    uint32_t band_px = use_gdma ? VK_GDMA_HALF_PX : VK_TILE_MAX_PIXELS;
    int32_t max_rows = (int32_t)(band_px / (uint32_t)rw);
    if (max_rows < 1) max_rows = 1;

    if (!use_gdma) {
        gdma_wait_slot(0u);
        gdma_wait_slot(1u);
    }

    vk_sram_tile_t tile;
    for (int32_t y = ry; y < ry + rh; y += max_rows) {
        int32_t h = (y + max_rows <= ry + rh) ? max_rows : (ry + rh - y);
        uint8_t slot = 0u;
        uint16_t *buf = s_sram_tile;
        if (use_gdma) {
            slot = s_tile_idx;
            s_tile_idx ^= 1u;
            int64_t wt0 = esp_timer_get_time();
            gdma_wait_slot(slot);
            s_prof_memcpy_us += (uint64_t)(esp_timer_get_time() - wt0);
            buf = s_sram_tile + (size_t)slot * VK_GDMA_HALF_PX;
        }

        vk_fb_target_init(&tile.fb, buf, rw, h);
        tile.tail = vk_host_tile_tail(buf, band_px, (size_t)rw * h);
        tile.inner = make_inner_target(&tile.fb);
        tile.ox = rx;
        tile.oy = y;
        vk_draw_target_t draw = { .ops = &s_tile_ops, .self = &tile };

        int64_t rt0 = esp_timer_get_time();
        bool rendered = vk_app_render_region(&s_vk_app, &draw, rx, y, rw, h);
        vk_app_set_target(&s_vk_app, NULL);
        if (!rendered) return false;
        s_prof_render_us += (uint64_t)(esp_timer_get_time() - rt0);

        if (waited && s_cfg.display.wait_vsync) {
            int64_t vt0 = esp_timer_get_time();
            s_cfg.display.wait_vsync();
            uint64_t elapsed = (uint64_t)(esp_timer_get_time() - vt0);
            s_prof_vsync_us += elapsed;
            *waited = elapsed >= 1000000u / configTICK_RATE_HZ;
            waited = NULL;
        }

        int64_t mt0 = esp_timer_get_time();
        size_t total_bytes = (size_t)rw * (size_t)h * sizeof(uint16_t);
        if (use_gdma && ((total_bytes & 63u) == 0u)) {
            uint16_t *dst = psram_fb + (size_t)y * (size_t)sw;
            if (esp_async_memcpy(s_gdma_mcp, dst, buf, total_bytes,
                                 gdma_mcp_done_cb, s_gdma_done_sem[slot]) == ESP_OK) {
                s_gdma_busy[slot] = true;
            } else {
                memcpy(dst, buf, total_bytes);
            }
        } else {
            size_t row_bytes = (size_t)rw * sizeof(uint16_t);
            for (int32_t row = 0; row < h; row++) {
                memcpy(psram_fb + (size_t)(y + row) * (size_t)sw + rx,
                       buf + (size_t)row * (size_t)rw,
                       row_bytes);
            }
        }
        s_prof_memcpy_us += (uint64_t)(esp_timer_get_time() - mt0);
    }
    return true;
#endif
}

/* ---------------- Port 3: Partition & Custom Persistence ---------------- */

static const esp_partition_t *find_ui_partition(void)
{
    const char *label = s_cfg.startup.partition_label != NULL ? s_cfg.startup.partition_label : "ui_a";
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, label);
}

static bool storage_can_persist(void)
{
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION) {
        return find_ui_partition() != NULL;
    }
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_CUSTOM) {
        return s_cfg.startup.custom_storage_ops != NULL &&
               s_cfg.startup.custom_storage_ops->save != NULL;
    }
    return false;
}

static bool storage_load(uint8_t *dst, uint32_t cap, uint32_t *out_size)
{
    if (dst == NULL || cap == 0u || out_size == NULL) return false;
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_CUSTOM) {
        if (s_cfg.startup.custom_storage_ops != NULL &&
            s_cfg.startup.custom_storage_ops->load != NULL) {
            return s_cfg.startup.custom_storage_ops->load(
                s_cfg.startup.custom_storage_self, dst, cap, out_size);
        }
        return false;
    }
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION) {
        const esp_partition_t *part = find_ui_partition();
        if (part == NULL) {
            ESP_LOGW(TAG, "UI partition '%s' not found; using fallback",
                     s_cfg.startup.partition_label ? s_cfg.startup.partition_label : "ui_a");
            return false;
        }
        vk_persist_header_t hdr;
        if (esp_partition_read(part, 0, &hdr, sizeof(hdr)) != ESP_OK) return false;
        if (hdr.magic != VK_PERSIST_MAGIC || hdr.version != VK_PERSIST_VERSION ||
            hdr.payload_sz == 0u || hdr.payload_sz > cap ||
            sizeof(hdr) + hdr.payload_sz > part->size) {
            ESP_LOGI(TAG, "UI partition '%s' empty or uninitialized (magic=0x%08x); using fallback",
                     part->label, (unsigned)hdr.magic);
            return false;
        }
        if (esp_partition_read(part, sizeof(hdr), dst, hdr.payload_sz) != ESP_OK) return false;
        uint32_t crc = esp_rom_crc32_le(0u, dst, hdr.payload_sz);
        if (crc != hdr.crc32) {
            ESP_LOGW(TAG, "UI partition '%s' CRC mismatch (got 0x%08x != 0x%08x); falling back",
                     part->label, (unsigned)crc, (unsigned)hdr.crc32);
            return false;
        }
        *out_size = hdr.payload_sz;
        ESP_LOGI(TAG, "Loaded persisted UI from partition '%s' (%u B, CRC OK)",
                 part->label, (unsigned)hdr.payload_sz);
        return true;
    }
    return false;
}

static bool storage_save(const uint8_t *src, uint32_t size)
{
    if (src == NULL || size == 0u) return false;
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_CUSTOM) {
        if (s_cfg.startup.custom_storage_ops != NULL &&
            s_cfg.startup.custom_storage_ops->save != NULL) {
            return s_cfg.startup.custom_storage_ops->save(
                s_cfg.startup.custom_storage_self, src, size);
        }
        return false;
    }
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION) {
        const esp_partition_t *part = find_ui_partition();
        if (part == NULL) return false;
        size_t total = sizeof(vk_persist_header_t) + (size_t)size;
        if (total > part->size) {
            ESP_LOGE(TAG, "Bundle %u B exceeds partition '%s' (%u B)",
                     (unsigned)size, part->label, (unsigned)part->size);
            return false;
        }
        size_t erase_sz = (total + 4095u) & ~((size_t)4095u);
        if (esp_partition_erase_range(part, 0, erase_sz) != ESP_OK) return false;
        /* Write payload FIRST, then header LAST so power loss mid-write never leaves valid magic */
        if (esp_partition_write(part, sizeof(vk_persist_header_t), src, size) != ESP_OK) return false;
        vk_persist_header_t hdr = {
            .magic = VK_PERSIST_MAGIC,
            .version = VK_PERSIST_VERSION,
            .payload_sz = size,
            .crc32 = esp_rom_crc32_le(0u, src, size),
        };
        if (esp_partition_write(part, 0, &hdr, sizeof(hdr)) != ESP_OK) return false;
        ESP_LOGI(TAG, "Solidified UI bundle (%u B) into partition '%s'", (unsigned)size, part->label);
        return true;
    }
    return false;
}

/* ---------------- Default Boot Splash (WAIT_TRANSPORT / No Fallback) ---------------- */

static inline uint16_t splash_rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((uint16_t)(r & 0xF8u) << 8) |
                      ((uint16_t)(g & 0xFCu) << 3) |
                      ((uint16_t)b >> 3));
}

static void splash_fill_rect(uint16_t *fb, int32_t fw, int32_t fh,
                             int32_t x, int32_t y, int32_t w, int32_t h, uint16_t color)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > fw) w = fw - x;
    if (y + h > fh) h = fh - y;
    if (w <= 0 || h <= 0) return;
    for (int32_t row = y; row < y + h; row++) {
        uint16_t *dst = fb + row * fw + x;
        for (int32_t col = 0; col < w; col++) dst[col] = color;
    }
}

static void draw_boot_splash(uint16_t *fb)
{
    int32_t w = s_cfg.display.width;
    int32_t h = s_cfg.display.height;
    if (fb == NULL || w <= 0 || h <= 0) return;

    if (s_cfg.startup.on_splash != NULL) {
        s_cfg.startup.on_splash(fb, w, h, s_cfg.user);
        return;
    }

    /* Clean built-in dark slate boot splash with centered ViewKiln geometric emblem */
    const uint16_t bg     = splash_rgb565(15, 23, 42);    /* #0F172A */
    const uint16_t card   = splash_rgb565(30, 41, 59);    /* #1E293B */
    const uint16_t border = splash_rgb565(51, 65, 85);    /* #334155 */
    const uint16_t accent = splash_rgb565(56, 189, 248);  /* #38BDF8 */
    const uint16_t dim    = splash_rgb565(100, 116, 139); /* #64748B */

    splash_fill_rect(fb, w, h, 0, 0, w, h, bg);
    int32_t cw = w > 360 ? 320 : (w - 32);
    int32_t ch = h > 220 ? 180 : (h - 32);
    int32_t cx = (w - cw) / 2;
    int32_t cy = (h - ch) / 2;
    splash_fill_rect(fb, w, h, cx - 1, cy - 1, cw + 2, ch + 2, border);
    splash_fill_rect(fb, w, h, cx, cy, cw, ch, card);

    /* Minimal geometric V-emblem in the center of the card */
    int32_t ex = w / 2;
    int32_t ey = cy + 36;
    for (int32_t dy = 0; dy < 44; dy++) {
        int32_t off = (44 - dy) / 2;
        splash_fill_rect(fb, w, h, ex - off - 6, ey + dy, 8, 1, accent);
        splash_fill_rect(fb, w, h, ex + off - 2, ey + dy, 8, 1, accent);
    }
    /* Subtle status track bar at bottom of card */
    int32_t bw = cw - 96;
    int32_t bx = cx + 48;
    int32_t by = cy + ch - 44;
    splash_fill_rect(fb, w, h, bx, by, bw, 6, border);
    splash_fill_rect(fb, w, h, bx, by, bw / 3, 6, accent);
    splash_fill_rect(fb, w, h, ex - 44, by + 16, 88, 3, dim);
}

/* ---------------- Port 2: Built-in Transport Backends ---------------- */

#if VK_ENABLE_HMR
static int usb_jtag_read(void *self, uint8_t *buf, size_t max_len, uint32_t timeout_ms)
{
    (void)self;
    return usb_serial_jtag_read_bytes(buf, max_len, pdMS_TO_TICKS(timeout_ms));
}

static void usb_jtag_write(void *self, const uint8_t *buf, size_t len)
{
    (void)self;
    usb_serial_jtag_write_bytes(buf, len, pdMS_TO_TICKS(50));
}

static int uart_tr_read(void *self, uint8_t *buf, size_t max_len, uint32_t timeout_ms)
{
    uart_port_t port = (uart_port_t)(intptr_t)self;
    if (!max_len) return 0;
    /* IDF waits again for the rest of a short read. Block for the first
     * byte only, then drain available bytes without delaying small events. */
    int first = uart_read_bytes(port, buf, 1, pdMS_TO_TICKS(timeout_ms));
    if (first <= 0 || max_len == 1) return first;
    int more = uart_read_bytes(port, buf + 1, max_len - 1, 0);
    return more > 0 ? first + more : first;
}

static void uart_tr_write(void *self, const uint8_t *buf, size_t len)
{
    int port = (int)(intptr_t)self;
    uart_write_bytes((uart_port_t)port, buf, len);
}

static void transport_write_str(const char *s)
{
    if (s_transport_ready && s_transport_ops.write != NULL && s != NULL) {
        s_transport_ops.write(s_transport_self, (const uint8_t *)s, strlen(s));
    }
}

#if VK_DEV_MODE
static const char *startup_kind_name(vk_esp32_startup_kind_t k)
{
    switch (k) {
        case VK_ESP32_STARTUP_PARTITION:      return "partition";
        case VK_ESP32_STARTUP_WAIT_TRANSPORT: return "wait_transport";
        case VK_ESP32_STARTUP_CUSTOM:         return "custom";
        default:                              return "embedded";
    }
}

static const char *transport_kind_name(vk_esp32_transport_kind_t k)
{
    switch (k) {
        case VK_ESP32_TRANSPORT_USB_JTAG: return "usb_jtag";
        case VK_ESP32_TRANSPORT_UART:     return "uart";
        case VK_ESP32_TRANSPORT_CUSTOM:   return "custom";
        default:                          return "none";
    }
}

static char s_info_buf[1536];
static uint32_t s_boot_id;

static void transport_send_device_info(void)
{
    const esp_partition_t *part = (s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION)
                                      ? find_ui_partition() : NULL;
    const vk_host_device_info_t info = {
        .chip             = CONFIG_IDF_TARGET,
        .width            = (int32_t)s_cfg.display.width,
        .height           = (int32_t)s_cfg.display.height,
        .color_format     = "rgb565",
        .arena_bytes      = (uint32_t)sizeof(s_vk_arena),
#if CONFIG_IDF_TARGET_ESP32S3
        .fixed_arena_abi  = "xtensa32",
#endif
        .max_bundle_bytes = (uint32_t)s_rx_cap,
        .startup          = startup_kind_name(s_cfg.startup.kind),
        .partition        = part != NULL ? part->label : "",
        .partition_bytes  = part != NULL ? (uint32_t)part->size : 0u,
        .can_persist      = storage_can_persist(),
        .transport        = transport_kind_name(s_cfg.transport.kind),
        .dev_mode         = true,
        .rx_slots         = 2,
        .boot_id          = s_boot_id,
        .fps              = s_last_fps,
    };
    size_t n = vk_host_format_catalog(s_info_buf, sizeof(s_info_buf), &info, s_cfg.caps,
                                      s_cap_count, s_cfg.catalog);
    if (!n) transport_write_str(VK_HOST_INFO_ERROR);
    if (n > 0u && s_transport_ops.write != NULL) {
        s_transport_ops.write(s_transport_self, (const uint8_t *)s_info_buf, n);
    }
}

static uint32_t host_now_ms(void);
static void transport_send_assets_list(void)
{
    char *buf = s_info_buf;
    const size_t buf_sz = sizeof(s_info_buf);
    int pos = snprintf(buf, buf_sz, "VK_ASSETS");
    if (pos < 0 || (size_t)pos >= buf_sz) return;
    bool first = true;
    for (uint32_t i = 0u; i < VK_ESP32_MAX_EXT_ASSETS && (size_t)pos + 24u < buf_sz; i++) {
        if (!s_ext_assets[i].used) continue;
        int n = snprintf(buf + pos, buf_sz - (size_t)pos, "%s%08x=%08x",
                         first ? " " : ",",
                         (unsigned)s_ext_assets[i].id,
                         (unsigned)s_ext_assets[i].crc32);
        if (n > 0) pos += n;
        first = false;
    }
    if ((size_t)pos + 2u < buf_sz) {
        buf[pos++] = '\n';
        buf[pos] = '\0';
    }
    if (s_transport_ops.write != NULL) {
        s_transport_ops.write(s_transport_self, (const uint8_t *)buf, (size_t)pos);
    }
}
#endif

static uint8_t s_rx_chunk[1024];

static void transport_rx_task(void *arg)
{
    (void)arg;
    uint8_t *rx = s_rx_chunk;
    char cmd_line[32];
    uint32_t cmd_len = 0u;
    bool in_binary_frame = false;
    int64_t last_byte_us = 0;

    for (;;) {
        int n = s_transport_ops.read(s_transport_self, rx, sizeof(s_rx_chunk), 50u);
        int64_t now_us = esp_timer_get_time();
        /* Expire stale input before consuming even the first read after a gap. */
        if ((in_binary_frame || cmd_len) && now_us - last_byte_us > 600000LL) {
            if (in_binary_frame) vk_hmr_reset(&s_hmr, s_hmr.buf, s_rx_cap);
            in_binary_frame = false;
            cmd_len = 0u;
        }
        if (n <= 0) continue;
        last_byte_us = now_us;

        int off = 0;
        while (off < n) {
            if (!in_binary_frame) {
                uint8_t b = rx[off];
                /* Detect start of binary HMR1 / HMR2 frame ('H') */
                if (cmd_len == 0u && b == 'H') {
                    in_binary_frame = true;
                    vk_hmr_reset(&s_hmr, s_hmr.buf, s_rx_cap);
                    continue;
                }
                off++;
                if (b == '\n' || b == '\r') {
                    if (cmd_len > 0u && cmd_len < sizeof(cmd_line)) {
                        cmd_line[cmd_len] = '\0';
#if VK_DEV_MODE
                        if (strcmp(cmd_line, "VK_INFO") == 0) {
                            transport_send_device_info();
                        } else if (strcmp(cmd_line, "VK_ASSETS_LIST") == 0) {
                            transport_send_assets_list();
                        } else if (strcmp(cmd_line, "VK_TELEM_ON") == 0) {
                            s_telem_stream = true;
                            transport_write_str("VK_OK\n");
                        } else if (strcmp(cmd_line, "VK_TELEM_OFF") == 0) {
                            s_telem_stream = false;
                            transport_write_str("VK_OK\n");
                        } else if (cmd_line[0] == 'T' && cmd_line[1] == ' ') {
                            bool sent = s_dev_touch && xQueueSend(s_dev_touch, cmd_line, 0) == pdTRUE;
                            if (sent) ui_wake();
                            transport_write_str(sent ? "TOK\n" : "VK_INPUT_FULL\n");
                        }
#endif
                    }
                    cmd_len = 0u;
                } else if (b != 0u && cmd_len + 1u < sizeof(cmd_line)) {
                    cmd_line[cmd_len++] = (char)b;
                } else {
                    cmd_len = sizeof(cmd_line); /* discard through delimiter */
                }
            } else {
                uint8_t byte_in = rx[off++];
                int rc = vk_hmr_feed(&s_hmr, &byte_in, 1u);
                if (rc == 1) {
                    __atomic_store_n(&s_rx_frame_ready, 1u, __ATOMIC_RELEASE);
                    ui_wake();
                    while (__atomic_load_n(&s_rx_frame_ready, __ATOMIC_ACQUIRE)) vTaskDelay(1);
                    in_binary_frame = false;
                } else if (rc < 0) {
                    transport_write_str("VK_HMR_ERR_FRAME\n");
                    vk_hmr_reset(&s_hmr, s_hmr.buf, s_rx_cap);
                    in_binary_frame = false;
                    cmd_len = 0u;
                }
            }
        }
    }
}

static void transport_init(void)
{
#if VK_DEV_MODE
    /* A reset can leave the USB-UART bridge connected. Not a device identity. */
    s_boot_id = esp_random();
    if (!s_boot_id) s_boot_id = 1u;
#endif
    s_rx_cap = s_cfg.transport.max_vkp_bytes > 0u ? s_cfg.transport.max_vkp_bytes : VK_ESP32_DEFAULT_VKP_BYTES;
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION ||
        s_cfg.startup.kind == VK_ESP32_STARTUP_CUSTOM ||
        s_cfg.transport.kind != VK_ESP32_TRANSPORT_NONE) {
        s_rx_buf[0] = (uint8_t *)heap_caps_malloc(s_rx_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_cfg.transport.kind == VK_ESP32_TRANSPORT_NONE) return;
        s_rx_buf[1] = (uint8_t *)heap_caps_malloc(s_rx_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_rx_buf[0] == NULL || s_rx_buf[1] == NULL) {
            heap_caps_free(s_rx_buf[1]);
            s_rx_buf[1] = NULL;
            ESP_LOGE(TAG, "PSRAM bundle buffer alloc (%u B x2) failed", (unsigned)s_rx_cap);
            return;
        }
    }

    if (s_cfg.transport.kind == VK_ESP32_TRANSPORT_NONE) return;

    if (s_cfg.transport.kind == VK_ESP32_TRANSPORT_USB_JTAG) {
        usb_serial_jtag_driver_config_t ucfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
        ucfg.rx_buffer_size = 16384;
        ucfg.tx_buffer_size = 2048;
        if (usb_serial_jtag_driver_install(&ucfg) == ESP_OK) {
            s_transport_ops.read = usb_jtag_read;
            s_transport_ops.write = usb_jtag_write;
            s_transport_self = NULL;
            s_transport_ready = true;
        }
    } else if (s_cfg.transport.kind == VK_ESP32_TRANSPORT_UART) {
        uart_port_t port = (uart_port_t)s_cfg.transport.uart_port;
        int baud = s_cfg.transport.baud_rate > 0 ? s_cfg.transport.baud_rate : 921600;
        uart_config_t ucfg = {
            .baud_rate = baud,
            .data_bits = UART_DATA_8_BITS,
            .parity = UART_PARITY_DISABLE,
            .stop_bits = UART_STOP_BITS_1,
            .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        };
        if (uart_param_config(port, &ucfg) == ESP_OK &&
            uart_driver_install(port, 16384, 2048, 0, NULL, 0) == ESP_OK) {
#ifdef UART_HW_FIFO_LEN
            /* Leave room for bytes arriving during display/PSRAM contention.
             * The driver still works at its default if tuning is unavailable. */
            (void)uart_set_rx_full_threshold(port, UART_HW_FIFO_LEN(port) / 2);
#endif
            s_transport_ops.read = uart_tr_read;
            s_transport_ops.write = uart_tr_write;
            s_transport_self = (void *)(intptr_t)port;
            s_transport_ready = true;
        }
    } else if (s_cfg.transport.kind == VK_ESP32_TRANSPORT_CUSTOM &&
               s_cfg.transport.custom_ops != NULL &&
               s_cfg.transport.custom_ops->read != NULL) {
        s_transport_ops = *s_cfg.transport.custom_ops;
        s_transport_self = s_cfg.transport.custom_self;
        s_transport_ready = true;
    }

}

static void transport_start(void)
{
    if (!s_transport_ready) return;
    vk_hmr_reset(&s_hmr, vk_host_receive_buffer(s_active, s_rx_buf[0], s_rx_buf[1]), s_rx_cap);
    if (xTaskCreatePinnedToCore(transport_rx_task, "vk_tr_rx", 6144, NULL, 6, NULL,
                                s_cfg.transport.task_core) != pdPASS) {
        s_transport_ready = false;
        ESP_LOGE(TAG, "Cannot start HMR receiver");
    }
}

#endif /* VK_ENABLE_HMR */

static void bridge_on_click(void *user, uint32_t uid);
static void bridge_on_signal(void *user, uint32_t signal_id, int32_t value);

static void retire_page(void)
{
    bool live = vk_app_is_live(&s_vk_app);
    vk_app_retire(&s_vk_app);
    vk_data_close(s_cfg.data);
    if (live && s_cfg.on_unmount) s_cfg.on_unmount(&s_vk_app, s_cfg.user);
    vk_app_deinit(&s_vk_app);
}

static const char *install_page(vk_host_pages_t *pages, vk_host_image_t image,
                                bool keep_screen, uint32_t screen)
{
    if (pages->driver && !vk_host_pages_drain(pages)) return "VK_HMR_ERR_PAINT\n";
    retire_page();
    const vk_app_callbacks_t cbs = {.on_click = bridge_on_click, .on_signal = bridge_on_signal};
    if (!image.bytes || !vk_app_prepare_viewport(&s_vk_app, s_vk_arena, sizeof(s_vk_arena),
            image.bytes, image.size, NULL, &cbs, NULL, NULL, s_cfg.display.width, s_cfg.display.height))
        return "VK_HMR_ERR_MOUNT\n";
    vk_app_set_resource_provider(&s_vk_app, &s_ext_provider);
    if (s_effects.layer_surface || s_effects.backdrop_surface) vk_app_set_effects(&s_vk_app, &s_effects);
    vk_app_set_input_mode(&s_vk_app, VK_COMPONENT_INPUT_TOUCH);
    if (!bind_page_data()) return "VK_HMR_ERR_BIND\n";
    if (keep_screen) vk_app_show_screen(&s_vk_app, screen);
    if (pages->driver) {
        vk_gui_repaint_all(&s_vk_app.gui);
        if (!vk_host_pages_present(pages, &s_vk_app, true, paint_page, &s_vk_app) ||
            !vk_host_pages_drain(pages)) return "VK_HMR_ERR_PAINT\n";
        return NULL;
    }
    bool waited = false;
    bool painted = render_rect_via_sram(0, 0, s_cfg.display.width, s_cfg.display.height, &waited);
    gdma_wait_slot(0);
    gdma_wait_slot(1);
    if (!painted) return "VK_HMR_ERR_PAINT\n";
    vk_app_repaint_clear(&s_vk_app);
    return NULL;
}

static bool activate_page(vk_host_image_t image, bool reload)
{
    if (!vk_app_activate(&s_vk_app)) return false;
    s_active = image;
    vk_data_activate(s_cfg.data);
    if (s_cfg.on_mount) s_cfg.on_mount(&s_vk_app, reload, s_cfg.user);
    return true;
}

static const char *replace_page(vk_host_pages_t *pages, bool *mounted, vk_host_image_t next, bool persist, bool keep_screen)
{
    if (persist && !storage_can_persist()) return "VK_PERSIST_UNSUPPORTED\n";
    /* A plain package can be measured without disturbing the live state. */
    if (!next.bytes || next.size < 4u) return "VK_HMR_ERR_MOUNT\n";
    size_t need = vk_app_measure_ram_min(next.bytes, next.size, NULL);
    if (!need || need > sizeof(s_vk_arena)) return "VK_HMR_ERR_MOUNT\n";
    if (pages->driver && !vk_host_pages_drain(pages)) {
        vk_gui_repaint_all(&s_vk_app.gui);
        return "VK_HMR_ERR_PAINT\n";
    }
    const char *error = install_page(pages, next, keep_screen, keep_screen ? vk_app_current_screen(&s_vk_app) : 0);
#if VK_ENABLE_HMR
    if (!error && persist) {
        if ((s_ext_assets_persist_needed && !ext_assets_save_to_partition()) ||
            !storage_save(next.bytes, next.size)) error = "VK_PERSIST_ERR_SAVE\n";
        else s_ext_assets_persist_needed = false;
    }
#endif
    if (!error && !activate_page(next, true)) error = "VK_HMR_ERR_MOUNT\n";
    if (error) {
        *mounted = s_active.bytes && !install_page(pages, s_active, false, 0) && activate_page(s_active, true);
        if (!*mounted) retire_page();
        return error;
    }
    *mounted = true;
    return NULL;
}

#if VK_ENABLE_HMR
static void transport_poll_frame(vk_host_pages_t *pages, bool *mounted)
{
    if (!__atomic_load_n(&s_rx_frame_ready, __ATOMIC_ACQUIRE)) return;
    vk_hmr_kind_t kind = vk_hmr_frame_kind(&s_hmr);
    const char *reply;
    if (kind == VK_HMR_KIND_EXT_ASSET) {
        uint32_t id, flags, size;
        const uint8_t *payload;
        bool ok = vk_hmr_parse_asset_payload(s_hmr.buf, s_hmr.total, &id, &flags, &payload, &size)
               && ext_asset_upsert(id, flags, payload, size);
        if (ok) {
            s_ext_assets_persist_needed = true;
            if (*mounted) vk_gui_repaint_all(&s_vk_app.gui);
        }
        reply = ok ? "VK_ASSET_OK\n" : "VK_ASSET_ERR\n";
    } else {
        bool persist = kind == VK_HMR_KIND_PERSIST_VKP || s_cfg.startup.persist_on_hmr;
        vk_host_image_t next = {s_hmr.buf, s_hmr.total};
        reply = replace_page(pages, mounted, next, persist, false);
        if (!reply) {
            s_using_boot_bundle = persist;
            reply = persist ? "VK_PERSIST_OK\n" : "VK_HMR_OK\n";
        }
    }
    vk_hmr_reset(&s_hmr, vk_host_receive_buffer(s_active, s_rx_buf[0], s_rx_buf[1]), s_rx_cap);
    transport_write_str(reply);
    __atomic_store_n(&s_rx_frame_ready, 0u, __ATOMIC_RELEASE);
}
#else
static void transport_init(void)
{
    s_rx_cap = s_cfg.transport.max_vkp_bytes > 0u ? s_cfg.transport.max_vkp_bytes : VK_ESP32_DEFAULT_VKP_BYTES;
    if (s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION ||
        s_cfg.startup.kind == VK_ESP32_STARTUP_CUSTOM) {
        s_rx_buf[0] = (uint8_t *)heap_caps_malloc(s_rx_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_rx_buf[0] == NULL) {
            ESP_LOGE(TAG, "PSRAM boot buffer alloc (%u B) failed", (unsigned)s_rx_cap);
        }
    }
}

static void transport_poll_frame(vk_host_pages_t *pages, bool *mounted)
{
    (void)pages;
    (void)mounted;
}
#endif

/* ---------------- Port 4: Capability Dispatch & Core-1 UI Loop ---------------- */

static uint32_t host_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static void bridge_on_click(void *user, uint32_t uid)
{
    (void)user;
    if (s_cfg.on_click != NULL) s_cfg.on_click(&s_vk_app, uid, s_cfg.user);
}

static void bridge_on_signal(void *user, uint32_t signal_id, int32_t value)
{
    (void)user;
    for (uint32_t i = 0u; i < s_cap_count; i++) {
        if (s_cap_hashes[i] == signal_id) {
            if (s_cfg.caps[i].handler != NULL) {
                s_cfg.caps[i].handler(&s_vk_app, value, s_cfg.user);
            }
            return;
        }
    }
    if (vk_device_command(s_cfg.catalog, &s_vk_app, signal_id, value)) return;
    if (s_cfg.on_signal != NULL) {
        s_cfg.on_signal(&s_vk_app, signal_id, value, s_cfg.user);
    }
}

static void ui_task(void *arg)
{
    (void)arg;
#if configUSE_TASK_NOTIFICATIONS
    __atomic_store_n(&s_ui_task, xTaskGetCurrentTaskHandle(), __ATOMIC_RELEASE);
#endif
    transport_init();
    ext_assets_load_from_partition();
    vk_host_pages_t display = {0};
    vk_host_pages_t *pages = &display;
    vk_host_flip_t timed;
    if (s_cfg.display.flip) {
        init_pages(pages, &s_cfg.display);
        timed = *pages->driver;
        timed.wait = page_wait;
        pages->driver = &timed;
    } else {
#if !VK_FIXED_BACKDROP
        gdma_mcp_init();
#endif
    }

    ESP_LOGI(TAG, "arena=%u tile=%u layers=%u", (unsigned)sizeof(s_vk_arena),
             (unsigned)VK_TILE_BYTES, (unsigned)VK_ALLOCATE_LAYERS);
    if (!VK_FIXED_BACKDROP && VK_ALLOCATE_LAYERS && s_fast_layer_surface.pixels == NULL) {
        s_fast_layer_surface.pixels = (uint16_t *)heap_caps_malloc(
            VK_ESP32_FAST_LAYER_PIXELS * sizeof(uint16_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        s_fast_layer_surface.alpha = (uint8_t *)heap_caps_malloc(
            VK_ESP32_FAST_LAYER_PIXELS, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (s_fast_layer_surface.pixels != NULL && s_fast_layer_surface.alpha != NULL) {
            s_fast_layer_surface.pixel_capacity = VK_ESP32_FAST_LAYER_PIXELS;
            s_effects.fast_layer_surface = &s_fast_layer_surface;
        } else {
            if (s_fast_layer_surface.pixels != NULL) { heap_caps_free(s_fast_layer_surface.pixels); s_fast_layer_surface.pixels = NULL; }
            if (s_fast_layer_surface.alpha != NULL) { heap_caps_free(s_fast_layer_surface.alpha); s_fast_layer_surface.alpha = NULL; }
        }
    }

    if (!VK_FIXED_BACKDROP && VK_ALLOCATE_LAYERS && s_layer_surface.pixels == NULL) {
        s_layer_surface.pixels = (uint16_t *)heap_caps_malloc(
            VK_ESP32_LAYER_MAX_PIXELS * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_layer_surface.alpha = (uint8_t *)heap_caps_malloc(
            VK_ESP32_LAYER_MAX_PIXELS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (s_layer_surface.pixels != NULL && s_layer_surface.alpha != NULL) {
            s_layer_surface.pixel_capacity = VK_ESP32_LAYER_MAX_PIXELS;
            s_effects.layer_surface = &s_layer_surface;
        } else {
            if (s_layer_surface.pixels != NULL) { heap_caps_free(s_layer_surface.pixels); s_layer_surface.pixels = NULL; }
            if (s_layer_surface.alpha != NULL) { heap_caps_free(s_layer_surface.alpha); s_layer_surface.alpha = NULL; }
        }
    }

    /* Boot, recovery and reload all prepare the same way. No app callback
     * runs for an image that fails binding or first presentation. */
    bool mounted = false;
    int64_t start = esp_timer_get_time();
    if ((s_cfg.startup.kind == VK_ESP32_STARTUP_PARTITION ||
         s_cfg.startup.kind == VK_ESP32_STARTUP_CUSTOM) && s_rx_buf[0]) {
        uint32_t size = 0;
        if (storage_load(s_rx_buf[0], s_rx_cap, &size)) {
            vk_host_image_t image = {s_rx_buf[0], size};
            mounted = !install_page(pages, image, false, 0) && activate_page(image, false);
        }
    }
    if (!mounted && s_cfg.startup.fallback_bundle && s_cfg.startup.fallback_size) {
        vk_host_image_t image = {s_cfg.startup.fallback_bundle, s_cfg.startup.fallback_size};
        mounted = !install_page(pages, image, false, 0) && activate_page(image, false);
    }
    if (mounted) {
        ESP_LOGI(TAG, "Initial %dx%d install = %lld us", (int)s_cfg.display.width,
                 (int)s_cfg.display.height, (long long)(esp_timer_get_time() - start));
    } else {
        retire_page();
        if (!pages->driver) {
            draw_boot_splash(s_cfg.display.fb);
        } else if (vk_host_pages_drain(pages)) {
            draw_boot_splash(pages->back);
            if (!vk_host_pages_submit(pages) || !vk_host_pages_drain(pages))
                ESP_LOGE(TAG, "Boot splash presentation failed");
        }
    }

#if VK_ENABLE_HMR
    transport_start();
#endif
#if CONFIG_VK_TOUCH_INPUT
    int32_t last_x = 0, last_y = 0;
    bool contact = false;
#endif
#if VK_FIXED_BACKDROP
    /* Release the core between first paint and the first animation tick. */
    vTaskDelay(1);
#endif
    uint32_t fps_win_start_ms = host_now_ms();
    uint32_t fps_frames = 0;
    uint64_t fps_paint_us_sum = 0;
    bool resampled = false;

    for (;;) {
        transport_poll_frame(pages, &mounted);
        portENTER_CRITICAL(&s_reload_lock);
        vk_host_image_t reload = {s_reload_blob, s_reload_size};
        bool keep_scr = s_reload_preserve_screen;
        s_reload_blob = NULL;
        portEXIT_CRITICAL(&s_reload_lock);
        if (reload.bytes && reload.size && replace_page(pages, &mounted, reload, false, keep_scr))
            continue;
        if (!mounted) {
            ui_wait(20u);
            continue;
        }

        uint32_t t = host_now_ms();
#if VK_ENABLE_HMR && VK_DEV_MODE
        char line[32];
        for (int i = 0; i < 16 && s_dev_touch && xQueueReceive(s_dev_touch, line, 0) == pdTRUE; ++i)
            (void)vk_host_exec_sim_touch(&s_vk_app, line, t);
#endif
#if CONFIG_VK_TOUCH_INPUT
        if (s_cfg.display.touch_read != NULL) {
            int32_t tx = last_x, ty = last_y;
            bool pressed = s_cfg.display.touch_read(&tx, &ty);
            if (pressed) {
                last_x = tx;
                last_y = ty;
            }
            /* Keep the physical edge across app replacement. A held finger
             * must not press the new page, and idle polls own no release. */
            if (pressed || contact) {
                vk_backend_event_t event = {
                    .type = !pressed ? VK_BACKEND_EV_UP :
                        (contact ? VK_BACKEND_EV_MOVE : VK_BACKEND_EV_DOWN),
                    .x = last_x, .y = last_y
                };
                (void)vk_app_input(&s_vk_app, VK_INPUT_TOUCH, &event, t);
            }
            contact = pressed;
        }
#endif
        vk_app_step_t step = vk_app_step(&s_vk_app, t, update_page, s_cfg.user);
        bool display_waited = false;
#if VK_FIXED_BACKDROP
        /* A damage rect can depend on earlier paint outside the rect. */
        if (step.dirty) vk_gui_repaint_all(&s_vk_app.gui);
#endif
        bool frame_was_full = vk_app_repaint_is_full(&s_vk_app);
        uint32_t frame_rc = vk_app_repaint_count(&s_vk_app);
        if (pages->driver) {
            bool confirming = pages->pending;
            int64_t pt0 = esp_timer_get_time();
            uint64_t previous = s_prof_render_us + s_prof_vsync_us;
            bool ok = vk_host_pages_present(pages, &s_vk_app, step.dirty, paint_page, &s_vk_app);
            if (confirming && !pages->lost) fps_frames++;
            if (confirming || step.dirty) {
                uint64_t duration = esp_timer_get_time() - pt0;
                fps_paint_us_sum += duration;
                s_prof_memcpy_us += duration - (s_prof_render_us + s_prof_vsync_us - previous);
            }
            /* Sample input again immediately after submission. The next
             * iteration drains even if no new frame is dirty. */
            display_waited = ok && pages->pending;
            if (!ok) ui_wait(5u);
        } else if (step.dirty) {
            int64_t pt0 = esp_timer_get_time();
            bool painted = false;
            if (!frame_was_full && frame_rc > 0u) {
                /* Decide once for the batch, before writing the first tile.
                 * Small interactive damage need not wait for a scan. */
                bool sync = false;
                for (uint32_t ri = 0; s_cfg.display.wait_vsync && ri < frame_rc; ri++) {
                    vk_gui_rect_t rr;
                    if (visible_damage(ri, &rr) &&
                        rr.h >= (s_cfg.display.height + 1) / 2) {
                        sync = true;
                        break;
                    }
                }
                bool visible = false;
                for (uint32_t ri = 0; ri < frame_rc; ri++) {
                    vk_gui_rect_t rr;
                    if (visible_damage(ri, &rr)) {
                        visible = true;
                        if (!painted) s_prof_last_rr = rr;
                        painted = render_rect_via_sram(rr.x, rr.y, rr.w, rr.h,
                                                      sync ? &display_waited : NULL);
                        if (!painted) break;
                        sync = false;
                    }
                }
                /* Entirely offscreen damage consumes no frame or display wait.
                 * A failed paint must still be retried. */
                if (!visible) vk_app_repaint_clear(&s_vk_app);
            } else {
                painted = render_rect_via_sram(0, 0, s_cfg.display.width, s_cfg.display.height,
                                              &display_waited);
            }
            if (painted) {
                vk_app_repaint_clear(&s_vk_app);
                fps_paint_us_sum += (uint64_t)(esp_timer_get_time() - pt0);
                fps_frames++;
            }
            if (!painted) display_waited = false;
        }

        uint32_t elapsed = t - fps_win_start_ms;
        if (elapsed >= 1000u) {
            uint32_t real_fps = (fps_frames * 1000u + elapsed / 2u) / elapsed;
            s_last_fps = real_fps;
            if (s_cfg.on_fps != NULL) s_cfg.on_fps(&s_vk_app, real_fps, s_cfg.user);
            uint32_t avg_us = (fps_frames > 0u) ? (uint32_t)(fps_paint_us_sum / fps_frames) : 0u;
            uint32_t avg_vs = (fps_frames > 0u) ? (uint32_t)(s_prof_vsync_us / fps_frames) : 0u;
            uint32_t avg_rnd = (fps_frames > 0u) ? (uint32_t)(s_prof_render_us / fps_frames) : 0u;
            uint32_t avg_mcp = (fps_frames > 0u) ? (uint32_t)(s_prof_memcpy_us / fps_frames) : 0u;
            if (s_cfg.log_fps) {
                ESP_LOGI(TAG, "LIVE FPS=%u | tot=%u (rnd=%u mcp=%u vs=%u) | rr=(%d,%d,%d,%d) rc=%u",
                         (unsigned)real_fps, (unsigned)avg_us, (unsigned)avg_rnd,
                         (unsigned)avg_mcp, (unsigned)avg_vs,
                         (int)s_prof_last_rr.x, (int)s_prof_last_rr.y,
                         (int)s_prof_last_rr.w, (int)s_prof_last_rr.h,
                         (unsigned)frame_rc);
            }
#if VK_DEV_MODE
            if (s_telem_stream && s_transport_ready) {
                char tb[128];
                int n = snprintf(tb, sizeof(tb),
                                 "{\"event\":\"fps\",\"fps\":%u,\"rndUs\":%u,\"mcpUs\":%u}\n",
                                 (unsigned)real_fps, (unsigned)avg_rnd, (unsigned)avg_mcp);
                if (n > 0 && s_transport_ops.write != NULL) {
                    s_transport_ops.write(s_transport_self, (const uint8_t *)tb, (size_t)n);
                }
            }
#endif
            fps_win_start_ms = t;
            fps_frames = 0;
            fps_paint_us_sum = 0;
            s_prof_vsync_us = 0;
            s_prof_render_us = 0;
            s_prof_memcpy_us = 0;
        }
        /* Sample current time after a blocking display, without adding a
         * second delay. Unsynchronised work and failures still yield a tick. */
        if (display_waited) {
            resampled = false;
            continue;
        }
        uint32_t ms = vk_host_wait_ms(&s_vk_app, t, host_now_ms(),
                                      step.active || step.dirty ? 1u : 5u);
        if (!ms && !resampled && !step.dirty) {
            resampled = true;
            continue;
        }
        resampled = false;
        if (ms) ui_wait(ms);
        else vTaskDelay(1);
    }
}

esp_err_t vk_esp32_host_start(const vk_esp32_host_config_t *cfg)
{
    if (cfg == NULL || cfg->display.fb == NULL || cfg->display.width <= 0 || cfg->display.height <= 0) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg->startup.kind == VK_ESP32_STARTUP_EMBEDDED &&
        (cfg->startup.fallback_bundle == NULL || cfg->startup.fallback_size == 0u)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (cfg->startup.fallback_bundle != NULL &&
        (((uintptr_t)cfg->startup.fallback_bundle) & 3u) != 0u) {
        ESP_LOGE(TAG, "fallback_bundle %p is not 4-byte aligned (use .balign 4 / vk_embed_vkp)",
                 cfg->startup.fallback_bundle);
        return ESP_ERR_INVALID_ARG;
    }
#if defined(VK_EMBEDDED_IDS) && !VK_ENABLE_HMR
    if (cfg->startup.kind != VK_ESP32_STARTUP_EMBEDDED ||
        cfg->startup.fallback_size != UI_PACKAGE_BYTES || UI_PACKAGE_BYTES < 20u)
        return ESP_ERR_INVALID_ARG;
    uint32_t crc;
    memcpy(&crc, cfg->startup.fallback_bundle + 16, sizeof(crc));
    if (crc != UI_WORKSPACE_CRC) return ESP_ERR_INVALID_ARG;
#endif
    if (s_started) return ESP_ERR_INVALID_STATE;
    if (cfg->display.flip) {
        vk_host_pages_t check;
        if (cfg->display.wait_vsync || !init_pages(&check, &cfg->display))
            return ESP_ERR_INVALID_ARG;
    }
    s_cfg = *cfg;
    /* Isolated layers recursively enter paint while a parent is live.
     * Keep the existing floor for row-only and reloadable Hosts. */
    const uint32_t min_stack = VK_FIXED_BACKDROP && VK_ALLOCATE_LAYERS ? 24u * 1024u : 16u * 1024u;
    if (s_cfg.task_stack_bytes < min_stack) s_cfg.task_stack_bytes = min_stack;
    if (s_cfg.task_priority <= 0) s_cfg.task_priority = 5;

    if (!vk_device_validate(cfg->catalog, cfg->caps, cfg->cap_count)) return ESP_ERR_INVALID_ARG;
    if (cfg->catalog.modules) {
        bool touch = (vk_device_inputs(cfg->catalog) & VK_INPUT_TOUCH) != 0;
#if CONFIG_VK_TOUCH_INPUT
        if (touch && !cfg->display.touch_read) return ESP_ERR_INVALID_ARG;
        if (!touch) s_cfg.display.touch_read = NULL;
#else
        if (touch) return ESP_ERR_INVALID_ARG;
#endif
    }
    s_cap_count = cfg->cap_count;
    for (uint32_t i = 0; i < s_cap_count; ++i) s_cap_hashes[i] = vk_app_hash_name(cfg->caps[i].name);

#if VK_FIXED_BACKDROP
    if (cfg->display.width != UI_WIDTH || cfg->display.height != UI_HEIGHT)
        return ESP_ERR_INVALID_ARG;
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    s_backdrop.scratch = heap_caps_malloc(UI_BACKDROP_SCRATCH_PIXELS * sizeof(uint16_t), caps);
    if (!s_backdrop.scratch) return ESP_ERR_NO_MEM;
    s_effects.backdrop_surface = &s_backdrop;
#if UI_BACKDROP_LAYER_PIXELS
    s_layer_surface.pixels = heap_caps_malloc(UI_BACKDROP_LAYER_PIXELS * sizeof(uint16_t), caps);
    s_layer_surface.alpha = heap_caps_malloc(UI_BACKDROP_LAYER_PIXELS, caps);
    if (!s_layer_surface.pixels || !s_layer_surface.alpha) goto no_memory;
    s_layer_surface.pixel_capacity = UI_BACKDROP_LAYER_PIXELS;
    s_effects.layer_surface = &s_layer_surface;
#endif
#endif
    s_started = true;
    s_using_boot_bundle = true;
#if VK_ENABLE_HMR && VK_DEV_MODE
    if (s_cfg.transport.kind != VK_ESP32_TRANSPORT_NONE && !s_dev_touch) {
        s_dev_touch = xQueueCreate(16, 32);
        if (!s_dev_touch) { s_started = false; return ESP_ERR_NO_MEM; }
    }
#endif
    BaseType_t ok = xTaskCreatePinnedToCore(
        ui_task, "vk_ui", s_cfg.task_stack_bytes, NULL, s_cfg.task_priority, NULL, s_cfg.task_core);
    if (ok == pdPASS) return ESP_OK;
#if VK_FIXED_BACKDROP
#if UI_BACKDROP_LAYER_PIXELS
no_memory:
    heap_caps_free(s_layer_surface.pixels);
    heap_caps_free(s_layer_surface.alpha);
    s_layer_surface = (vk_backend_layer_surface_t){0};
#endif
    heap_caps_free(s_backdrop.scratch);
    s_backdrop.scratch = NULL;
    s_effects = (vk_backend_effects_t){0};
#endif
    s_started = false;
    return ESP_ERR_NO_MEM;
}

void vk_esp32_host_request_reload(const uint8_t *blob, uint32_t size, bool preserve_screen)
{
    portENTER_CRITICAL(&s_reload_lock);
    s_reload_blob = blob;
    s_reload_size = size;
    s_reload_preserve_screen = preserve_screen;
    portEXIT_CRITICAL(&s_reload_lock);
    ui_wake();
}

bool vk_esp32_host_save_bundle(const uint8_t *blob, uint32_t size)
{
    if (blob == NULL || size == 0u || !storage_can_persist()) return false;
    return storage_save(blob, size);
}

bool vk_esp32_host_using_boot_bundle(void)
{
    return s_using_boot_bundle;
}
