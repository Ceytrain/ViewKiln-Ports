/* SPDX-License-Identifier: Apache-2.0
 * Optional NSH diagnostic. Timing includes synchronous driver setup and wait.
 */
#include "vk_dma2d_target.h"

#define VK_MEASURE(name, op) do { \
  uint64_t begin = vk_rt_now_us(); \
  int rc = 0; \
  for (unsigned k = 0; k < count && !rc; k++) { rc = (op); } \
  unsigned tenths = (unsigned)((vk_rt_now_us() - begin) * 10 / count); \
  printf("%s=%u.%u(%d) ", name, tenths / 10, tenths % 10, rc); \
} while (0)

static int vk_dma2d_bench(void)
{
  const unsigned unit = 128 * 128;
  uint8_t *mask = vk_rt_mem_alloc(64, unit * 10);
  if (!mask)
    {
      return -ENOMEM;
    }

  uintptr_t src = (uintptr_t)mask;
  uintptr_t dst = src + 4 * unit;
  uintptr_t tmp = dst + 2 * unit;
  uint16_t *hw = (uint16_t *)dst;
  uint16_t *ref = (uint16_t *)tmp;
  vk_dma2d_target_t t;
  int status = 0;

  for (unsigned i = 0; i < 4 * unit; i++)
    {
      mask[i] = (uint8_t)i;
    }

  vk_dma2d_target_init(&t, ref, 0, 0, 128, 128);
  for (unsigned test = 0; test < 4; test++)
    {
      uint32_t rgb = test < 2 ? 0xff0000 : 0x2a79ed;
      unsigned opa = test & 1 ? 128 : 255;
      unsigned diff = 0;
      unsigned worst = 0;
      for (unsigned i = 0; i < unit; i++)
        {
          hw[i] = ref[i] = test < 2 ? 31 : (uint16_t)(i * 7919);
        }

      t.draw.sw.ops->blit_a8(t.draw.sw.self, 0, 0, mask, 128, 128,
                             128, rgb << 8 | 255, opa);
      int rc = ccm4211_dma2d_blend_a8(src, 128, dst, 128, 128, 128, rgb, opa);
      for (unsigned i = 0; i < unit; i++)
        {
          diff += hw[i] != ref[i];
          for (int j = 0; j < 3; j++)
            {
              int shift = j == 0 ? 0 : j == 1 ? 5 : 11;
              int bits = j == 1 ? 63 : 31;
              unsigned delta = abs(((hw[i] >> shift) & bits) -
                                   ((ref[i] >> shift) & bits));
              if (delta > worst) worst = delta;
            }
        }

      printf("A8 %06x/%u rc=%d diff=%u/%u max=%u 0/64/128/255=%04x,%04x,%04x,%04x\n",
             (unsigned)rgb, opa, rc, diff, unit, worst, hw[0], hw[64],
             hw[128], hw[255]);
      if (rc || worst > 1) status = -EIO;
    }

  /* The 2x2 DMA transfer needs a padded source pitch. */
  vk_dma2d_target_init(&t, ref, 0, 0, 2, 2);
  unsigned count = 1000;
  mask[0] = 64;
  mask[1] = 48;
  mask[2] = mask[4] = 96;
  mask[3] = mask[5] = 32;
  printf("2 square us(rc) ");
  VK_MEASURE("swA8", (t.draw.sw.ops->blit_a8(t.draw.sw.self, 0, 0,
             mask, 2, 2, 2, 0xff0000ff, 255), 0));
  VK_MEASURE("A8", ccm4211_dma2d_blend_a8(src,4,dst,2,2,2,0xff0000,255));
  for (unsigned i = 0; i < 6; i++) mask[i] = i;

  for (unsigned n = 4; n <= 128; n *= 2)
    {
      count = n <= 32 ? 200 : 32;
      int fmt = CCM4211_DMA2D_FMT_RGB565;
      vk_dma2d_target_init(&t, ref, 0, 0, n, n);
      printf("\n%u square x%u us(rc)\n", n, count);
      VK_MEASURE("swA8", (t.draw.sw.ops->blit_a8(t.draw.sw.self, 0, 0,
                 mask, n, n, n, 0xff0000ff, 128), 0));
      VK_MEASURE("A8", ccm4211_dma2d_blend_a8(src,n,dst,n,n,n,0xff0000,128));
      VK_MEASURE("fill", ccm4211_dma2d_fill_rgb565(dst,n,n,n,31));
      VK_MEASURE("copy", ccm4211_dma2d_copy_rgb565(src,n,dst,n,n,n));
      VK_MEASURE("pfc", ccm4211_dma2d_pfc(src,n,CCM4211_DMA2D_FMT_BGRA8888,
                                         dst,n,fmt,n,n));
      printf("\n");
      VK_MEASURE("565", ccm4211_dma2d_blend_rgb565(src,n,dst,n,dst,n,n,n,128));
      VK_MEASURE("bgra", ccm4211_dma2d_blend_bgra(src,n,dst,n,dst,n,n,n,128));
      VK_MEASURE("H", ccm4211_dma2d_mirror(src,dst,fmt,n,n,1));
      VK_MEASURE("V", ccm4211_dma2d_mirror(src,dst,fmt,n,n,2));
      printf("\n");
      for (int a = 0; a < 360; a += 90)
        {
          printf("%d", a);
          VK_MEASURE("deg", ccm4211_dma2d_blit_rotate(src,n,n,dst,n,a,tmp,4*unit));
        }

      struct ccm4211_dma2d_rotany_s req =
        {
          .fg_addr = src, .fg_fmt = fmt, .fg_w = n, .fg_h = n,
          .fg_cx = n/2, .fg_cy = n/2, .fg_alpha = 255,
          .bg_addr = dst, .bg_fmt = fmt, .bg_w = n, .bg_h = n,
          .bg_cx = n/2, .bg_cy = n/2, .dst_addr = tmp, .dst_fmt = fmt,
          .sinv = .5f, .cosv = .8660254f
        };
      VK_MEASURE("nearest", ccm4211_dma2d_rotate_any(&req));
      req.bilinear = true;
      VK_MEASURE("linear", ccm4211_dma2d_rotate_any(&req));
    }

  vk_rt_mem_free(mask);
  printf("\nbench done %d\n", status);
  return status;
}

#undef VK_MEASURE
