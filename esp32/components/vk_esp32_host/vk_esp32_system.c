#include "vk_esp32_device.h"

#if CONFIG_VK_TOUCH_INPUT
const vk_device_module_t vk_esp32_touch = {.name = "input.touch", .inputs = VK_INPUT_TOUCH};
#endif

#if CONFIG_VK_SYSTEM_METRICS
#ifdef VK_DEVICE_DESCRIBE
static vk_device_status_t unavailable(void *user, vk_device_value_t *out)
{
    (void)user;
    (void)out;
    return VK_DEVICE_UNAVAILABLE;
}
#define READ(fn) unavailable
#else
#define READ(fn) fn
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static vk_device_status_t uptime(void *user, vk_device_value_t *out)
{
    (void)user;
    out->number = (int32_t)(esp_timer_get_time() / 1000000);
    return VK_DEVICE_OK;
}

static vk_device_status_t internal(void *user, vk_device_value_t *out)
{
    (void)user;
    out->number = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
    return VK_DEVICE_OK;
}

static vk_device_status_t external(void *user, vk_device_value_t *out)
{
    (void)user;
    if (!heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) return VK_DEVICE_UNAVAILABLE;
    out->number = heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024;
    return VK_DEVICE_OK;
}

static vk_device_status_t external_used_percent(void *user, vk_device_value_t *out)
{
    (void)user;
    size_t total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    size_t available = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    if (!total || available > total) return VK_DEVICE_UNAVAILABLE;
    out->number = (int32_t)((100ULL * (total - available) + total / 2) / total);
    return VK_DEVICE_OK;
}

static vk_device_status_t internal_largest(void *user, vk_device_value_t *out)
{
    (void)user;
    out->number = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024;
    return VK_DEVICE_OK;
}

static vk_device_status_t external_largest(void *user, vk_device_value_t *out)
{
    (void)user;
    if (!heap_caps_get_total_size(MALLOC_CAP_SPIRAM)) return VK_DEVICE_UNAVAILABLE;
    out->number = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) / 1024;
    return VK_DEVICE_OK;
}

static vk_device_status_t tasks(void *user, vk_device_value_t *out)
{
    (void)user;
    out->number = uxTaskGetNumberOfTasks();
    return VK_DEVICE_OK;
}

#endif

static const vk_device_property_t properties[] = {
    {"system.uptime", VK_DEVICE_I32, 0, "s", READ(uptime)},
    {"memory.internal.free", VK_DEVICE_I32, 0, "KiB", READ(internal)},
    {"memory.external.free", VK_DEVICE_I32, 0, "KiB", READ(external)},
    {"system.tasks", VK_DEVICE_I32, 0, "", READ(tasks)},
    {"memory.internal.largest", VK_DEVICE_I32, 0, "KiB", READ(internal_largest)},
    {"memory.external.largest", VK_DEVICE_I32, 0, "KiB", READ(external_largest)},
    {"memory.external.used_percent", VK_DEVICE_I32, 0, "%", READ(external_used_percent)}
};

const vk_device_module_t vk_esp32_system = {
    .name = "system",
    .properties = properties,
    .property_count = sizeof(properties) / sizeof(properties[0])
};
#endif
