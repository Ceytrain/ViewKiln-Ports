/****************************************************************************
 * vk_nuttx_host.h
 *
 * ViewKiln NuttX 4-Port Runtime Extension:
 *   - Declarative named hardware capability table (FNV-1a hashed, zero magic IDs)
 *   - Optional data binding and bounded event inbox
 ****************************************************************************/
#ifndef VK_NUTTX_HOST_H
#define VK_NUTTX_HOST_H

#include <stdbool.h>
#include <stdint.h>
#include "viewkiln/viewkiln.h"
#include "hosts/vk_data_port.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VK_NUTTX_CAP_ARG_NONE = 0,
    VK_NUTTX_CAP_ARG_BOOL = 1,
    VK_NUTTX_CAP_ARG_I32  = 2,
} vk_nuttx_cap_arg_t;

typedef struct {
    const char         *name;        /* e.g. "motor.move", "device.wifi" */
    vk_nuttx_cap_arg_t  arg_type;
    const char         *description; /* Exposed in VK_INFO manifest JSON */
    void              (*handler)(vk_app_t *app, int32_t value, void *user);
} vk_nuttx_cap_t;

#define VK_NUTTX_CAP_EXPORT(cap_name, cap_arg, cap_desc, cap_fn) \
    { .name = (cap_name), .arg_type = (cap_arg), .description = (cap_desc), .handler = (cap_fn) }

/** Register declarative firmware capabilities before starting vk_runtime. */
void vk_nuttx_register_caps(const vk_nuttx_cap_t *caps, uint32_t count, void *user);

/* Before startup. All storage and module descriptions remain caller-owned. */
void vk_nuttx_register_data(vk_data_port_t *port, vk_device_catalog_t catalog);

#ifdef __cplusplus
}
#endif

#endif /* VK_NUTTX_HOST_H */
