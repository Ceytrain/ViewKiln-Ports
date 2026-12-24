/* Native build with the IDF project's generated sdkconfig.h. */
#include "device.h"
#include "viewkiln/workspace/vk_host.h"

vk_host_config_t vk_device_description(void)
{
    return (vk_host_config_t){
        .catalog = catalog,
        .info = {
            .chip = CONFIG_IDF_TARGET, .width = MONITOR_WIDTH, .height = MONITOR_HEIGHT,
#if CONFIG_VK_ENABLE_HMR
            .max_bundle_bytes = VK_ESP32_DEFAULT_VKP_BYTES,
            .arena_bytes = VK_ESP32_DEFAULT_ARENA_U64 * sizeof(uint64_t),
#if CONFIG_IDF_TARGET_ESP32S3
            .fixed_arena_abi = "xtensa32",
#endif
#endif
        }
    };
}
