# `vk_esp32_wifi_transport` — Wireless Wi-Fi TCP Transport Plugin (Port 2)

Plugs directly into `vk_esp32_host`'s Port 2 (`VK_ESP32_TRANSPORT_CUSTOM`) so you can query device capabilities, hot-preview VK Apps, and persist to Flash wirelessly over Wi-Fi.

## Firmware Usage (3 Lines)
```c
static vk_esp32_wifi_transport_t s_wifi_tr;
ESP_ERROR_CHECK(vk_esp32_wifi_transport_init(&s_wifi_tr, 9200));

cfg.transport.kind        = VK_ESP32_TRANSPORT_CUSTOM;
cfg.transport.custom_ops  = vk_esp32_wifi_transport_ops();
cfg.transport.custom_self = &s_wifi_tr;
```

## CLI Usage
```bash
# Auto-discover wireless boards on LAN (UDP 49200) alongside USB/serial boards
vk device scan

# Zero-flag push when a single wireless board is on LAN, or specify explicit endpoint
vk device info --port tcp://192.168.1.50:9200
vk device push --port tcp://192.168.1.50:9200
vk device push --port tcp://192.168.1.50:9200 --persist
vk device monitor --port tcp://192.168.1.50:9200
```
