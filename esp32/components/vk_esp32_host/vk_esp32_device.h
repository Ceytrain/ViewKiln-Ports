/* Portable parts of the ESP-IDF Host configuration. */
#ifndef VK_ESP32_DEVICE_H
#define VK_ESP32_DEVICE_H
#include "sdkconfig.h"
#include "viewkiln/workspace/vk_device.h"

#define VK_ESP32_DEFAULT_VKP_BYTES 262144u
#define VK_ESP32_DEFAULT_ARENA_U64 6144u

#ifdef __cplusplus
extern "C" {
#endif
#if CONFIG_VK_SYSTEM_METRICS
extern const vk_device_module_t vk_esp32_system;
#endif
#if CONFIG_VK_TOUCH_INPUT
extern const vk_device_module_t vk_esp32_touch;
#endif
#ifdef __cplusplus
}
#endif
#endif
