/* ViewKiln ESP-IDF Wi-Fi TCP Custom Transport (Port 2 Plugin)
 *
 * Plugs directly into `cfg.transport` (`VK_ESP32_TRANSPORT_CUSTOM`) so
 * `vk device info / push [--persist] / monitor --port tcp://<ip>:9200`
 * works wirelessly over Wi-Fi with zero changes to `vk_esp32_host` or core.
 */
#ifndef VK_ESP32_WIFI_TRANSPORT_H
#define VK_ESP32_WIFI_TRANSPORT_H

#include <stdint.h>
#include "esp_err.h"
#include "vk_esp32_host.h"

#ifdef __cplusplus
extern "C" {
#endif

#define VK_ESP32_WIFI_DEFAULT_PORT   9200u
#define VK_ESP32_WIFI_DISCOVERY_PORT 49200u

typedef struct {
    int      listen_fd;
    int      client_fd;
    int      udp_fd;
    uint16_t port;
} vk_esp32_wifi_transport_t;

/** Bind & listen on 0.0.0.0:<tcp_port> (default 9200 if 0). Call after Wi-Fi IP is ready. */
esp_err_t vk_esp32_wifi_transport_init(vk_esp32_wifi_transport_t *tr, uint16_t tcp_port);

/** Close sockets cleanly. */
void vk_esp32_wifi_transport_deinit(vk_esp32_wifi_transport_t *tr);

/** Return static const vtable for `cfg.transport.custom_ops`. */
const vk_esp32_transport_ops_t *vk_esp32_wifi_transport_ops(void);

#ifdef __cplusplus
}
#endif

#endif /* VK_ESP32_WIFI_TRANSPORT_H */
