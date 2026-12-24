#include "vk_esp32_host.h"
#include "esp_heap_caps.h"
#define VK_UI_BUNDLE_IMPLEMENTATION
#include <ui_bundle.h>

static esp_err_t start_ui(vk_esp32_display_t panel)
{
    vk_esp32_host_config_t cfg = VK_ESP32_HOST_DEFAULT_CONFIG();
    cfg.display = panel;
    cfg.transport.kind = VK_ESP32_TRANSPORT_NONE;
    cfg.startup.kind = VK_ESP32_STARTUP_EMBEDDED;
    cfg.startup.fallback_bundle = vk_ui_bundle;
    cfg.startup.fallback_size = VK_UI_BUNDLE_SIZE;
    return vk_esp32_host_start(&cfg);
}

void app_main(void)
{
    /* Replace the RAM display with a BSP-provided RGB565 framebuffer. */
    uint16_t *fb = heap_caps_calloc_prefer((size_t)UI_WIDTH * UI_HEIGHT, sizeof(uint16_t), 2,
                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                          MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    ESP_ERROR_CHECK(fb ? ESP_OK : ESP_ERR_NO_MEM);
    vk_esp32_display_t display = {.width = UI_WIDTH, .height = UI_HEIGHT, .fb = fb};
    ESP_ERROR_CHECK(start_ui(display));
}
