/* Optional ESP-IDF RGB565 adapter for the continuous two-page bounce path.
 * Include from the BSP that already depends on esp_lcd. The panel IRQs and
 * submission must be serialized on the core that created the panel. */
#ifndef VK_ESP32_RGB_H
#define VK_ESP32_RGB_H
#include "hosts/vk_pages.h"
#include "esp_attr.h"
#include "esp_ipc.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

typedef struct {
    vk_host_flip_t flip;
    esp_lcd_panel_handle_t panel;
    SemaphoreHandle_t signal;
    TickType_t timeout;
    int cpu, width, height;
    uint16_t *requested;
    uint32_t loaded, before, pending;
    esp_err_t status;
} vk_esp32_rgb_t;

/* Call from on_frame_buf_complete. The driver has latched the next
 * source, but the panel has not necessarily started the next frame. */
static inline void IRAM_ATTR vk_esp32_rgb_loaded(vk_esp32_rgb_t *s)
{
    __atomic_store_n(&s->loaded, __atomic_load_n(&s->loaded, __ATOMIC_RELAXED)+1u, __ATOMIC_RELEASE);
}

/* Forward the wake flag to ESP-IDF from on_vsync. A scan edge without
 * a post-submit load completion cannot release a page. */
static inline bool IRAM_ATTR vk_esp32_rgb_vsync(vk_esp32_rgb_t *s)
{
    BaseType_t wake = pdFALSE;
    if (__atomic_load_n(&s->pending, __ATOMIC_ACQUIRE) &&
        __atomic_load_n(&s->loaded, __ATOMIC_ACQUIRE) != s->before) {
        __atomic_store_n(&s->pending, 0u, __ATOMIC_RELEASE);
        xSemaphoreGiveFromISR(s->signal, &wake);
    }
    return wake == pdTRUE;
}

static inline void vk_esp32_rgb_request(void *ctx)
{
    vk_esp32_rgb_t *s = ctx;
    s->status = esp_lcd_panel_draw_bitmap(s->panel, 0, 0, s->width, s->height, s->requested);
    if (s->status == ESP_OK) {
        s->before = __atomic_load_n(&s->loaded, __ATOMIC_ACQUIRE);
        __atomic_store_n(&s->pending, 1u, __ATOMIC_RELEASE);
    }
}

static inline bool vk_esp32_rgb_submit(void *ctx, uint16_t *page)
{
    vk_esp32_rgb_t *s = ctx;
    if (__atomic_load_n(&s->pending, __ATOMIC_ACQUIRE)) return false;
    s->requested = page;
    if (xPortGetCoreID() == s->cpu) vk_esp32_rgb_request(s);
    else if (esp_ipc_call_blocking(s->cpu, vk_esp32_rgb_request, s) != ESP_OK) return false;
    return s->status == ESP_OK;
}

static inline bool vk_esp32_rgb_ready(void *ctx)
{
    vk_esp32_rgb_t *s = ctx;
    return __atomic_load_n(&s->pending, __ATOMIC_ACQUIRE) == 0u;
}

static inline bool vk_esp32_rgb_wait(void *ctx)
{
    vk_esp32_rgb_t *s = ctx;
    return xSemaphoreTake(s->signal, s->timeout) == pdTRUE && vk_esp32_rgb_ready(ctx);
}

/* Bind before enabling IRQs. Use internal RAM for s and a dedicated,
 * initially empty binary semaphore. fb0 is the initial scanout page. */
static inline bool vk_esp32_rgb_bind(vk_esp32_rgb_t *s, esp_lcd_panel_handle_t panel,
                                    uint16_t *fb0, int width, int height,
                                    SemaphoreHandle_t signal, TickType_t timeout)
{
    if (!s || !panel || !fb0 || width <= 0 || height <= 0 || !signal || !timeout) return false;
    vk_esp32_rgb_t state = {
        .flip = {s, fb0, vk_esp32_rgb_submit, vk_esp32_rgb_ready, vk_esp32_rgb_wait, NULL},
        .panel = panel, .signal = signal, .timeout = timeout, .cpu = xPortGetCoreID(),
        .width = width, .height = height
    };
    *s = state;
    return true;
}
#endif
