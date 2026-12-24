#include "vk_esp32_device.h"

#define MONITOR_WIDTH 800
#define MONITOR_HEIGHT 480

static const vk_device_module_t *const modules[] = {
#if CONFIG_VK_SYSTEM_METRICS
    &vk_esp32_system,
#endif
#if CONFIG_VK_TOUCH_INPUT
    &vk_esp32_touch,
#endif
    NULL
};
static const vk_device_catalog_t catalog = {modules, sizeof(modules) / sizeof(modules[0]) - 1};
