# NuttX application

Copy this directory to `apps/graphics/vk_runtime` in a NuttX CMake project. Enable `CONFIG_GRAPHICS_VK_RUNTIME=y` and a working framebuffer or character LCD driver. Use your configured board and apps checkout. The example below uses shell placeholders. Pass absolute paths for both files and directories.

```sh
cmake -S nuttx -B out -DBOARD_CONFIG=<board>:<config> -DVK_ROOT=/path/to/runtime -DVK_FIXED_IDS=/path/to/ports/nuttx/example/ui_bundle.h
cmake --build out
```

The [fixed command](fixed.c) embeds the application, uses the generic Port and draws at the top left of `/dev/fb0` or `/dev/lcd0`. In NSH run `vk_runtime` for the first frame or `vk_runtime 20 20` for a tap and the resulting frame. The sample prints checksums of submitted rows and exits. Keep one display owner. For a product, replace the injected tap with input from the board and call `vk_board_ui_tick` from the UI loop. No separate receiver, file streams or external filesystem are needed for this path.

## Task stack

`CONFIG_GRAPHICS_VK_RUNTIME_STACKSIZE=0` selects a starting point. Simple fixed images use 8 KiB. If `UI_HOST_LAYERS` is set, the CMake build selects 16 KiB because a nested pass can enter the renderer again. The receiver keeps its 8 KiB default. A positive setting overrides either value. Check the high-water mark with your interrupts, drivers and deepest UI. Revisit saved board configurations that explicitly specify 8192. The task stack is separate from the application arena and the row buffers.

## Optional development receiver

Configure a separate build directory with `CONFIG_GRAPHICS_VK_RUNTIME_ENABLE_HMR=y`. Omit `VK_FIXED_IDS`. Set `CONFIG_GRAPHICS_VK_RUNTIME_SERIAL_PATH` to one dedicated UART or USB CDC terminal. The secondary `CONFIG_GRAPHICS_VK_RUNTIME_USB_PATH` is optional. Do not point either at the active NSH console. The [receiver](vk_runtime_main.c) uses file streams. Set the receive buffer, tile, arena and task stack to fit the hardware. A successful link alone does not ensure sufficient heap. The default 256 KiB receiver and 32 KiB tile require a larger target than the fixed example.

[Display adapter](vk_rt_port.c) · [Build registration](CMakeLists.txt) · [Configuration](Kconfig) · [Platform notes](../README.md)
