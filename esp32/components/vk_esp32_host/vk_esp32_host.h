/* ViewKiln ESP-IDF Turnkey Device Runtime (`VKDP1`)
 * Spec: core/protocol/spec/DEVICE_RUNTIME.md
 *
 * 4 Orthogonal Pluggable Ports:
 *   1. display   — Board BSP framebuffer, VSYNC, touch
 *   2. transport — NONE | USB_JTAG | UART | CUSTOM (Wi-Fi/BLE/CAN)
 *   3. startup   — EMBEDDED | PARTITION (two-phase Flash solidification) | WAIT_TRANSPORT | CUSTOM
 *   4. caps      — Declarative named hardware capabilities (FNV-1a hashed, zero magic numbers)
 */
#ifndef VK_ESP32_HOST_H
#define VK_ESP32_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "vk_esp32_device.h"
#include "esp_err.h"
#include "viewkiln/viewkiln.h"
#include "hosts/vk_data_port.h"
#include "hosts/vk_pages.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Set CONFIG_VK_ENABLE_HMR=n (or -DVK_ENABLE_HMR=0) in production builds to strip HMR to 0 bytes. */
#ifndef VK_ENABLE_HMR
#if defined(CONFIG_VK_ENABLE_HMR)
#define VK_ENABLE_HMR CONFIG_VK_ENABLE_HMR
#elif defined(CONFIG_IDF_TARGET)
#define VK_ENABLE_HMR 0
#else
#define VK_ENABLE_HMR 1
#endif
#endif

/** VK_DEV_MODE=0 hides discovery and telemetry only. Disable HMR to remove the receiver. */
#ifndef VK_DEV_MODE
#if !VK_ENABLE_HMR
#define VK_DEV_MODE 0
#elif defined(CONFIG_VK_DEV_MODE)
#define VK_DEV_MODE CONFIG_VK_DEV_MODE
#elif defined(CONFIG_IDF_TARGET)
#define VK_DEV_MODE 0
#else
#define VK_DEV_MODE 1
#endif
#endif

/* ---------------- Port 1: Display ---------------- */

typedef struct {
    int32_t   width;
    int32_t   height;
    uint16_t *fb;                                        /* RGB565 framebuffer (PSRAM or SRAM) */
    void    (*wait_vsync)(void);                         /* Optional: NULL to skip VSYNC wait */
    bool    (*touch_read)(int32_t *out_x, int32_t *out_y); /* Optional: NULL for non-touch */
    const vk_host_flip_t *flip; /* Optional, borrowed. fb is the initial writable page. */
} vk_esp32_display_t;

/* ---------------- Port 2: Transport (VKDP1 / HMR1 / HMR2) ---------------- */

typedef enum {
    VK_ESP32_TRANSPORT_NONE     = 0, /* Production off: zero RX task, zero RX buffer */
    VK_ESP32_TRANSPORT_USB_JTAG = 1, /* Default: built-in USB-Serial-JTAG (COM9) */
    VK_ESP32_TRANSPORT_UART     = 2, /* UART port + baud_rate */
    VK_ESP32_TRANSPORT_CUSTOM   = 3, /* User-provided { read, write } (Wi-Fi TCP, BLE, CAN...) */
} vk_esp32_transport_kind_t;

typedef struct {
    int  (*read)(void *self, uint8_t *buf, size_t max_len, uint32_t timeout_ms);
    void (*write)(void *self, const uint8_t *buf, size_t len);
} vk_esp32_transport_ops_t;

typedef struct {
    vk_esp32_transport_kind_t       kind;
    uint32_t                        max_vkp_bytes; /* Default: 262144 (256 KB) */
    int                             uart_port;     /* For UART mode (e.g. UART_NUM_1) */
    int                             baud_rate;     /* For UART mode (default: 921600) */
    const vk_esp32_transport_ops_t *custom_ops;    /* For CUSTOM mode */
    void                           *custom_self;
    int                             task_core;     /* Default: 0 (Core 0) */
} vk_esp32_transport_config_t;

/* ---------------- Port 3: Startup & Persistence Storage ---------------- */

typedef enum {
    VK_ESP32_STARTUP_EMBEDDED       = 0, /* Default: mount compiled-in fallback_bundle (.rodata) */
    VK_ESP32_STARTUP_PARTITION      = 1, /* Mount from Flash data partition; fallback on blank/corrupt */
    VK_ESP32_STARTUP_WAIT_TRANSPORT = 2, /* Boot splash/blank and wait for first HMR1/HMR2 push */
    VK_ESP32_STARTUP_CUSTOM         = 3, /* User-provided { load, save } (LittleFS/SPIFFS/SD) */
} vk_esp32_startup_kind_t;

typedef struct {
    bool (*load)(void *self, uint8_t *dst, uint32_t cap, uint32_t *out_size);
    bool (*save)(void *self, const uint8_t *src, uint32_t size);
} vk_esp32_storage_ops_t;

typedef struct {
    vk_esp32_startup_kind_t       kind;
    const uint8_t                *fallback_bundle;    /* Boot bundle (EMBEDDED) or brick-proof fallback */
    uint32_t                      fallback_size;
    const char                   *partition_label;    /* For PARTITION mode (e.g. "ui_a") */
    bool                          persist_on_hmr;     /* If true, even HMR1 auto-persists; HMR2 always persists */
    const vk_esp32_storage_ops_t *custom_storage_ops; /* For CUSTOM mode */
    void                         *custom_storage_self;
    void (*on_splash)(uint16_t *fb, int32_t w, int32_t h, void *user); /* Optional custom boot splash */
} vk_esp32_startup_config_t;

/* ---------------- Port 4: Declarative Hardware Capabilities ---------------- */

typedef vk_host_cap_arg_t vk_esp32_cap_arg_t;
typedef vk_host_cap_t vk_esp32_cap_t;
#define VK_CAP_ARG_NONE VK_HOST_CAP_ARG_NONE
#define VK_CAP_ARG_BOOL VK_HOST_CAP_ARG_BOOL
#define VK_CAP_ARG_I32 VK_HOST_CAP_ARG_I32

#define VK_CAP_EXPORT(cap_name, cap_arg, cap_desc, cap_fn) \
    { .name = (cap_name), .arg_type = (cap_arg), .description = (cap_desc), .handler = (cap_fn) }

/* ---------------- Unified Host Config ---------------- */

typedef struct {
    vk_esp32_display_t          display;
    vk_esp32_transport_config_t transport;
    vk_esp32_startup_config_t   startup;

    const vk_esp32_cap_t       *caps;
    uint32_t                    cap_count;

    bool                        log_fps;          /* Default: true (1 Hz serial FPS log) */
    uint32_t                    task_stack_bytes; /* Host floor: 16 KiB, 24 KiB for layered fixed backdrops */
    int                         task_priority;    /* Default: 5 */
    int                         task_core;        /* Default: 1 (Core 1) */

    /* Optional. on_mount runs after first presentation and any requested save. */
    void (*on_mount)(vk_app_t *app, bool is_reload, void *user);
    void (*on_click)(vk_app_t *app, uint32_t uid, void *user);
    void (*on_signal)(vk_app_t *app, uint32_t signal_id, int32_t value, void *user);
    void (*on_tick)(vk_app_t *app, uint32_t now_ms, void *user);
    void (*on_fps)(vk_app_t *app, uint32_t fps, void *user);
    void *user;
    vk_device_catalog_t catalog;
    vk_data_port_t *data; /* Optional, caller-owned throughout UI task lifetime. */
    /* After revocation, before releasing a previously live page. Finish
     * package/arena loans before returning. Never called on failed candidates. */
    void (*on_unmount)(vk_app_t *app, void *user);
} vk_esp32_host_config_t;

#define VK_ESP32_HOST_DEFAULT_CONFIG() { \
    .display = { 0 },                    \
    .transport = {                       \
        .kind = VK_ESP32_TRANSPORT_USB_JTAG, \
        .max_vkp_bytes = VK_ESP32_DEFAULT_VKP_BYTES, \
        .uart_port = 1,                  \
        .baud_rate = 921600,             \
        .custom_ops = NULL,              \
        .custom_self = NULL,             \
        .task_core = 0,                  \
    },                                   \
    .startup = {                         \
        .kind = VK_ESP32_STARTUP_EMBEDDED, \
        .fallback_bundle = NULL,         \
        .fallback_size = 0u,             \
        .partition_label = "ui_a",       \
        .persist_on_hmr = false,         \
        .custom_storage_ops = NULL,      \
        .custom_storage_self = NULL,     \
        .on_splash = NULL,               \
    },                                   \
    .caps = NULL,                        \
    .cap_count = 0u,                     \
    .log_fps = VK_DEV_MODE,                     \
    .task_stack_bytes = 8192u,           \
    .task_priority = 5,                  \
    .task_core = 1,                      \
    .on_mount = NULL,                    \
    .on_click = NULL,                    \
    .on_signal = NULL,                   \
    .on_tick = NULL,                     \
    .on_fps = NULL,                      \
    .user = NULL,                        \
}

/** Start the ViewKiln Device Runtime (UI task + optional transport task). Non-blocking. */
esp_err_t vk_esp32_host_start(const vk_esp32_host_config_t *cfg);

/** Request an in-place fail-closed bundle hot-reload (e.g. Light/Dark theme switch). */
void vk_esp32_host_request_reload(const uint8_t *blob, uint32_t size, bool preserve_screen);

/** Persist a validated VK App bundle to configured storage (Partition/Custom) for OTA use. */
bool vk_esp32_host_save_bundle(const uint8_t *blob, uint32_t size);

/** True if running from boot bundle (embedded or persisted partition); false after volatile RAM HMR. */
bool vk_esp32_host_using_boot_bundle(void);

#ifdef __cplusplus
}
#endif

#endif /* VK_ESP32_HOST_H */
