#include "vk_esp32_host.h"
#include "../ui/dist/monitor_ids.h"
#include "waveshare_43_bsp.h"
#include "esp_log.h"
#include <inttypes.h>
#include "esp_rom_crc.h"
#include "esp_timer.h"

extern const uint8_t ui_start[] asm("_binary_monitor_vkp_start");
extern const uint8_t ui_end[] asm("_binary_monitor_vkp_end");

#include "device.h"
#ifndef VK_MONITOR_DIAGNOSTICS
#define VK_MONITOR_DIAGNOSTICS VK_DEV_MODE
#endif
#if VK_LCD_H_RES != MONITOR_WIDTH || VK_LCD_V_RES != MONITOR_HEIGHT
#error "Monitor dimensions do not match the BSP"
#endif

#if CONFIG_VK_SYSTEM_METRICS
static vk_device_binding_t slots[UI_DATA_PROPERTY_COUNT];
static vk_data_port_t data = {
    .storage = {.properties = slots, .property_count = sizeof(slots) / sizeof(slots[0])},
    .period_ms = 1000,
};
#if VK_MONITOR_DIAGNOSTICS
static int used;
static bool report_frame;
static bool clicked_this_tick;
static unsigned samples;

static void sample(vk_app_t *app, uint32_t now, void *user)
{
    (void)user;
    if (report_frame) {
        const uint8_t *fb = (const uint8_t *)waveshare_43_back_buffer();
        ESP_LOGI("monitor", "frame=%08" PRIx32 " memory=%08" PRIx32,
                 esp_rom_crc32_le(0, fb, VK_LCD_H_RES * VK_LCD_V_RES * 2),
                 esp_rom_crc32_le(0, fb + 240 * VK_LCD_H_RES * 2, (VK_LCD_V_RES - 240) * VK_LCD_H_RES * 2));
        report_frame = false;
    }
    if (clicked_this_tick) {
        report_frame = true; /* The host paints after this tick, read back on the following tick. */
        clicked_this_tick = false;
    }
    (void)app;
    if (used <= 0 || !data.session.started || data.session.last_ms != now) return;
    if (samples++ < 5 || samples % 60 == 0) {
        ESP_LOGI("monitor", "sample=%u at=%" PRIu32 " ms", samples, now);
        for (int i = 0; i < used; ++i) {
            ESP_LOGI("monitor", "%s=%" PRId32 " status=%d", slots[i].property->name, slots[i].last, slots[i].status);
        }
        report_frame = true;
    }
}

static void mounted(vk_app_t *app, bool reload, void *user)
{
    (void)reload;
    used = (int)data.session.count;
    ESP_LOGI("monitor", "bound=%d binding_bytes=%u", used, (unsigned)sizeof(slots));
    samples = 0;
    report_frame = false;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    sample(app, now, user);
}
#endif
#endif

#if CONFIG_VK_TOUCH_INPUT && VK_MONITOR_DIAGNOSTICS
static bool read_touch(int32_t *x, int32_t *y)
{
    static bool previous;
    bool down = waveshare_43_touch_read(x, y);
    if (down != previous) {
        ESP_LOGI("monitor", "input %s (%" PRId32 ",%" PRId32 ")", down ? "down" : "up", *x, *y);
        previous = down;
    }
    return down;
}

static void clicked(vk_app_t *app, uint32_t id, void *user)
{
    (void)app;
    (void)user;
#if CONFIG_VK_SYSTEM_METRICS
    clicked_this_tick = true;
#endif
    ESP_LOGI("monitor", "click uid=%" PRIu32, id);
}
#endif

void app_main(void)
{
    ESP_ERROR_CHECK(waveshare_43_bsp_init());
    vk_esp32_host_config_t cfg = VK_ESP32_HOST_DEFAULT_CONFIG();
    cfg.display = (vk_esp32_display_t){
        .width = VK_LCD_H_RES, .height = VK_LCD_V_RES,
        .fb = waveshare_43_back_buffer(), .wait_vsync = waveshare_43_wait_vsync,
#if CONFIG_VK_TOUCH_INPUT
#if VK_MONITOR_DIAGNOSTICS
        .touch_read = read_touch,
#else
        .touch_read = waveshare_43_touch_read,
#endif
#endif
    };
#if VK_DEV_MODE && CONFIG_ESP_CONSOLE_UART
    /* This board exposes the console UART on its USB bridge. */
    cfg.transport.kind = VK_ESP32_TRANSPORT_UART;
    cfg.transport.uart_port = CONFIG_ESP_CONSOLE_UART_NUM;
    cfg.transport.baud_rate = CONFIG_ESP_CONSOLE_UART_BAUDRATE;
#else
    cfg.transport.kind = VK_ESP32_TRANSPORT_NONE;
#endif
    cfg.startup.kind = VK_ESP32_STARTUP_EMBEDDED;
    cfg.startup.fallback_bundle = ui_start;
    cfg.startup.fallback_size = ui_end - ui_start;
    cfg.catalog = catalog;
    cfg.log_fps = false;
#if CONFIG_VK_SYSTEM_METRICS
    cfg.data = &data;
#if VK_MONITOR_DIAGNOSTICS
    cfg.on_mount = mounted;
    cfg.on_tick = sample;
#endif
#endif
#if CONFIG_VK_TOUCH_INPUT && VK_MONITOR_DIAGNOSTICS
    cfg.on_click = clicked;
#endif
    ESP_ERROR_CHECK(vk_esp32_host_start(&cfg));
}
