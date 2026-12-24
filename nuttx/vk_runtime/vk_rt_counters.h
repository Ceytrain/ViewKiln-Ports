/* SPDX-License-Identifier: Apache-2.0 */
#ifndef VK_RT_COUNTERS_H
#define VK_RT_COUNTERS_H

#include <stdint.h>

/* Successful accelerated draws, excluding display transfers. */
typedef struct
{
  uint32_t fills;
  uint32_t masks;
  uint32_t copies;
  uint32_t blends;
  uint32_t fill_pixels;
} vk_rt_counters_t;

#endif
