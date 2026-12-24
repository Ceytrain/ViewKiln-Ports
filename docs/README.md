# Port a display

Start with the Port closest to the firmware you already have. Keep the board support package and peripheral setup in the native project.

| Starting point | Guide | First check |
| --- | --- | --- |
| Working C99 display callback | [Generic example](../generic/example/main.c) · [CMake commands](../README.md#try-the-generic-project) | Two checksums after one simulated tap |
| ESP-IDF | [ESP-IDF integration](esp-idf.md) · [Minimal project](../esp32/minimal) | Render in memory before connecting the panel |
| NuttX | [NuttX command](../nuttx/vk_runtime/README.md) · [Display and memory notes](nuttx.md) | Present one frame to a configured LCD or framebuffer |
| ESP32-S3 with system readings | [System monitor](system-monitor.md) | Match the UI's device properties to the firmware catalog |

Use the fixed application header for the first display test. For replaceable applications, plan memory and confirm transport ownership separately. See [platform notices](../THIRD_PARTY_NOTICES.md) before distributing firmware.
