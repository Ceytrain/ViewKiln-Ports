# ViewKiln Ports

[Integration guides](docs/README.md) · [Third-party notices](THIRD_PARTY_NOTICES.md)

Start with the matching Runtime SDK. The parent pins both projects. A staged SDK also works. In your own project set `VK_ROOT` to its absolute path, regardless of the SDK folder name.

| Environment | Start here | First output |
| --- | --- | --- |
| C99 and CMake | [generic/example](generic/example/main.c) | Two RGB565 frame checksums |
| ESP-IDF | [esp32/minimal](docs/esp-idf.md) | In-memory RGB565 display, replace with your BSP |
| NuttX CMake | [nuttx/vk_runtime](nuttx/vk_runtime/README.md) | One-shot LCD or framebuffer command |

The three starters carry the same tiny thermostat export so each can be copied separately. Replace `ui_bundle.h` as a unit. On fixed builds the header contains both UI data and the compiler's plan. Only one translation unit should define `VK_UI_BUNDLE_IMPLEMENTATION`. A device that accepts other packages needs its own memory budget.

## Try the generic project

From this repository with a C99 toolchain and CMake 3.19+, run

```sh
cmake -S generic/example -B build/panel -DVK_ROOT=/absolute/path/to/sdk
cmake --build build/panel --config Release
```

Run the resulting `panel` executable. For this header the software renderer prints `bd6d4053` and `e5921d23`. Hardware backends may round colors differently. To try another UI, replace the header or configure with `-DVK_FIXED_IDS=/absolute/path/to/ui_bundle.h`.

Export directly into a copied firmware project with `vk build --project panel --format c -o path/to/firmware/ui`. Point `VK_FIXED_IDS` at the resulting `ui_bundle.h` and reconfigure the firmware build. The generic Port normally reuses a single RGB565 row. A live backdrop filter changes that budget. Check the full-page, scratch and layer counts in the export before deploying. The ESP-IDF fixed Host reuses the BSP's RGB565 page and allocates its effect buffers in PSRAM. See the [ESP-IDF memory notes](docs/esp-idf.md).

Keep the display driver, event loop, memory placement and transport policy in your firmware. The generic sample submits rows synchronously. Finish reading them before returning from `vk_board_present`. For DMA in flight or page flipping, use the Runtime Host scheduling contracts.

[Licenses and optional dependencies](THIRD_PARTY_NOTICES.md)
