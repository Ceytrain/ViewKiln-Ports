# ViewKiln ESP-IDF Wi-Fi TCP Custom Transport (Plugs into Port 2: VK_ESP32_TRANSPORT_CUSTOM)
idf_component_register(
    SRCS "vk_esp32_wifi_transport.c"
    INCLUDE_DIRS "."
    REQUIRES
        vk_esp32_host
        lwip
)
