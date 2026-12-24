# ESP-IDF
The minimal starter assumes 4 MiB of Flash and a single factory image without OTA. Use your own partition layout for production. The RAM display checks rendering without an LCD. Configure PSRAM for large frames and effects before running, then supply the board display callback. Native applications attaching the SDK retain their own partitions and sdkconfig.


The Runtime SDK supplies the engine component. ViewKiln Ports supplies the [Host](../esp32/components/vk_esp32_host/README.md) and optional transports. The [minimal project](../esp32/minimal/main/main.c) starts a fixed UI in RAM. Use a configured ESP-IDF environment. From `esp32/minimal` with the matching Runtime and Ports directories, run

```sh
idf.py -D VK_ROOT=/absolute/path/to/runtime -D VK_PORTS=/absolute/path/to/ports set-target esp32s3
idf.py build
```

The parent layout supplies both paths by default. You can copy `minimal/` alone and specify these paths. The RAM display needs no board driver. Replace it with an RGB565 BSP surface and input source to drive hardware.

For a fixed application with `UI_HOST_BACKDROP=1`, enable PSRAM for the board and check the application partition against the linked image. The Host paints the entire page on a change, reuses the display buffer, and skips the SRAM transfer tile. PSRAM must fit the scratch and layer allocations in addition to display pages and other project allocations. Layered fixed backdrops use a minimum UI task stack of 24 KiB. Check the actual high-water mark on your deepest interaction. Other builds retain the 16 KiB floor.

Use a BSP that exposes an exclusive back page for tear-free presentation. A single scanout buffer can expose partially painted pixels. This path does not give the reloadable Host a backdrop provider.

## Existing project

Before loading the IDF project in your top-level CMakeLists.txt, add

```cmake
set(VK_FIXED_IDS "${CMAKE_CURRENT_LIST_DIR}/main/ui_bundle.h")
include("${VK_PORTS}/esp32/viewkiln.cmake")
```

Set `VK_ROOT` to your Runtime SDK. In your application use [the main component](../esp32/minimal/main/CMakeLists.txt) and disable `CONFIG_VK_ENABLE_HMR` for this fixed application. Keep a single matching header. The Host takes its arena and layer requirements from it. For replaceable applications omit `VK_FIXED_IDS`, configure the receiver and budget for supported packages. For engine-only projects register `<SDK>/ports/esp32/components` and depend on `viewkiln` directly.

[Board example and external BSP requirements](system-monitor.md)

## System monitor

[System monitor](system-monitor.md) shows how to expose device readings and handle local UI actions. Provide your own compatible ESP-IDF component under
`esp32/examples/system_monitor/components/waveshare_43/` or point
`EXTRA_COMPONENT_DIRS` at the local components directory. The example does
not download a BSP. Check the driver licenses before distributing firmware.
For a first build without board drivers, start with `esp32/minimal`.
