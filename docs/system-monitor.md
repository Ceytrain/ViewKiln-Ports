# ESP32-S3 系统监视器

[React 页面](../esp32/examples/system_monitor/ui/App.tsx) · [固件入口](../esp32/examples/system_monitor/main/main.c) · [平台模块](../esp32/components/vk_esp32_host/vk_esp32_system.c)

目标板为 Waveshare ESP32-S3-Touch-LCD-4.3，800×480 RGB565、GT911、8 MB Flash 和 8 MB PSRAM。页面每秒读取运行时间、任务数和两种内存。页眉的可用内存由两项读数相加。PSRAM 占用达到 85% 时条形变色并提示紧张。缺数或过期时清空条形并禁用切换，计时器继续更新。有有效读数时点击「查看最大块」可对比总空闲量与最大连续空闲量。界面切换只修改 React 本地状态，固件的业务命令表为空。

## 接入本地 BSP

只想先跑通 SDK 时，选用 [ESP-IDF 最小工程](../esp32/minimal/)。系统监视器示例需要自行提供兼容的本地驱动，仓库不含 BSP，也不会从 Git 获取它。

将已获授权的 `waveshare_43` 组件放进本示例的 `components/waveshare_43/`，其中应包含 `CMakeLists.txt`。已有本地组件目录时，可在首次配置时传入 `-D EXTRA_COMPONENT_DIRS=/path/to/components`。组件应导出 `waveshare_43_bsp.h`，提供以下接口。

| 用途 | BSP 接口 |
| --- | --- |
| 尺寸与初始化 | `VK_LCD_H_RES`、`VK_LCD_V_RES`、`esp_err_t waveshare_43_bsp_init(void)` |
| RGB565 显示与同步 | `uint16_t *waveshare_43_back_buffer(void)`、`void waveshare_43_wait_vsync(void)` |
| 启用触摸时 | `bool waveshare_43_touch_read(int32_t *x, int32_t *y)` |

BSP 负责声明自身依赖。完全离线时，将触摸等依赖也放入本地组件目录。示例忽略本地 `components/` 和生成的 `dependencies.lock`。请在自己的固件工程中锁定依赖版本，分发前核对驱动及 ESP-IDF 组件的许可。

## 构建

在 Ports 仓的 `esp32/examples/system_monitor/` 目录运行。准备好 `vk` 和 ESP-IDF 5.5.4 环境。

```sh
vk build --project ui
idf.py set-target esp32s3
idf.py build
```

固件直接嵌入 `ui/dist/monitor.vkp`，修改界面后依次重跑 vk build 和 idf.py build。烧写前检查 [分区表](../esp32/examples/system_monitor/partitions.csv)，备份原程序。分区一致且引导程序兼容时可用 `idf.py -p COM8 app-flash monitor` 仅写应用区，请替换为实际串口。串口速率为 115200。关闭开发传输时仍保留本地数据绑定和触摸。监视器采样、帧校验与输入日志只用于开发模式或显式诊断测试。系统和 BSP 启动日志由平台配置。部署后无需电脑。

## 从同一份声明生成离线描述

示例随附默认关闭 HMR 的 [生成结果](../esp32/examples/system_monitor/ui/vk.device.json)。模块选择在 [device.h](../esp32/examples/system_monitor/main/device.h)，属性与输入由 [ESP32 模块](../esp32/components/vk_esp32_host/vk_esp32_system.c) 提供。更改配置后，先用 `idf.py reconfigure` 更新 build/config/sdkconfig.h。在同一示例目录用本机 C 编译器运行以下命令。下例按母仓目录定位 Runtime，独立接入时将 ../../../../runtime 换成 SDK 路径。命令中的 `$PWD` 表示示例目录的绝对路径。

```sh
cmake -S ../../../../runtime/hosts/describe -B build/describe "-DVK_DEVICE_SOURCE=$PWD/main/describe.c;$PWD/../../components/vk_esp32_host/vk_esp32_system.c" "-DVK_DEVICE_INCLUDE=$PWD/build/config;$PWD/../../components/vk_esp32_host"
cmake --build build/describe --config Release
cmake -E copy_if_different build/describe/vk.device.json ui/vk.device.json
vk build --project ui
```

[导出入口](../esp32/examples/system_monitor/main/describe.c) 只读取配置。开发版默认接收 256 KiB，固定工作区 48 KiB。嵌入版按应用生成的头文件确定工作区，无通用换包上限可承诺。自定义 Host 容量时，让导出入口和 Host 引用同一个配置值。板上权限由实际回调决定。

## 换平台或裁剪

- [ui](#界面工程) 用 `useDeviceValue("system.uptime", 0)` 读取时间，用 `DeviceMetric` 显示任务数及各内存读数。属性名称、类型和精度要与固件一致。离线清单见 [vk.device.json](../esp32/examples/system_monitor/ui/vk.device.json)。
- [main](../esp32/examples/system_monitor/main) 用只读模块指针数组组装目录。自定义模块可与系统模块共存，模块表和回调上下文应在使用期间保持有效。
- 开发板固件可在 `idf.py menuconfig` 同时打开 `CONFIG_VK_ENABLE_HMR` 和 `CONFIG_VK_DEV_MODE`，保留 UART 控制台。示例从控制台配置读取 UART 编号和速率，启动内置监视器后能接收 RAM 预览。关闭串口监控器再运行 `vk dev --project ui --device`。复位后固件先回到内置应用，仍在运行的 CLI 检测到 `bootId` 变化后重发当前工程。共享串口可能混入日志，量产配置保持默认关闭开发传输。
- `CONFIG_VK_SYSTEM_METRICS` 控制系统模块，`CONFIG_VK_TOUCH_INPUT` 控制触摸输入，`CONFIG_VK_ENABLE_HMR` 默认关闭于本示例。关闭数据模块后原包保留占位文字，按空属性清单重新构建原页面会报告缺少属性。BSP 启动仍初始化触控芯片。
- `VK_UNIFIED_INPUT_TEST=ON` 单独编译输入验收并替换监视器入口。正常构建请保持关闭。
- `VK_MONITOR_INPUT_TEST=ON` 仅供回归。其链接包装器在第 1、2、4 次读取时分别注入不可用、92% 和过期，并替代真实触摸，启动后回放三次触摸，预期忽略第一次并触发两次点击。交付时用 OFF 重新配置并检查固件符号。

## 界面工程

监视器的 React 工程。App.tsx 声明只读属性与本地切换操作，vk.device.json 列出示例固件能力。构建后使用 dist/monitor.vkp。

[App.tsx](../esp32/examples/system_monitor/ui/App.tsx) · [vk.device.json](../esp32/examples/system_monitor/ui/vk.device.json) · [viewkiln.config.json](../esp32/examples/system_monitor/ui/viewkiln.config.json)
