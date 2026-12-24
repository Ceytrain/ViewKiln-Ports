# esp32/components/vk_esp32_host

ESP-IDF 的显示、启动、输入与模块接入。Kconfig 控制系统读数和触摸，vk_esp32_system.c 只依赖平台 API 与设备接口。

[vk_esp32_system.c](vk_esp32_system.c) · [CMakeLists.txt](CMakeLists.txt) · [vk_esp32_host.c](vk_esp32_host.c) · [vk_esp32_host.h](vk_esp32_host.h)

## RGB 双页显示

单页工程继续使用 fb 和可选 wait_vsync。严格双页轮换时，fb 指向起始可写页，flip 指向长期有效的 vk_host_flip_t (`ViewKiln/runtime/hosts/vk_pages.h`)，wait_vsync 留空。两种模式互斥。应用工程不需要设置脏区数量、预绘制容量或提交队列。

[vk_esp32_rgb.h](vk_esp32_rgb.h) 是可选的 ESP-IDF RGB 适配器，供已有 esp_lcd 依赖的 BSP 使用。实测范围为 IDF 5.5.4 的连续扫描、两份紧密排列的 RGB565 帧缓冲、启用 bounce buffer。其他路径须先核实驱动的取页与归还时序。只提供一次 VSYNC 等待的驱动保持原接法。

在创建面板的核上，创建后、注册中断和启动扫描前，取出两份帧缓冲。初始扫描页为 fb0。rgb、专用的空二值信号量及其控制数据均由 BSP 持有，放在中断可访问的内部 RAM。超时由产品按屏幕周期与调度余量设定。

```c
// The BSP owns rgb, signal and both pages for the lifetime of the panel.
if (!vk_esp32_rgb_bind(&rgb, panel, fb0, width, height, signal, timeout_ticks))
    return ESP_ERR_INVALID_ARG;
cfg.display = (vk_esp32_display_t){
    .width = width, .height = height, .fb = fb1, .flip = &rgb.flip,
    .touch_read = read_touch
};
```

在现有 on_frame_buf_complete 中调用 `vk_esp32_rgb_loaded(&rgb)`。在 on_vsync 中调用 `vk_esp32_rgb_vsync(&rgb)` 并将返回值合入中断唤醒标志。随后按原流程启动面板与 Host。该适配器等到提交后的整帧载入完成，再以下一个扫描边沿为确认。超时后默认保持隔离，产品可提供 flip.recover 或通过驱动复位重新建立页面归属。

通用资源、失败与生命周期约定 (`ViewKiln/docs/guides/host-convergence.md`) · [上级目录](../README.md)
