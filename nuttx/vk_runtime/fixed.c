/* SPDX-License-Identifier: Apache-2.0 */
/* One-shot LCD/FB smoke test. Use the same callbacks in a product UI task. */
#include <nuttx/config.h>
#include <stdio.h>
#include <stdlib.h>
#include <ui_bundle.h>
#include "vk_board_app.h"
#include "vk_rt_port.h"

static vk_rt_display_t display;
static uint32_t hash;

bool vk_board_present(const uint16_t *pixels, uint16_t width, uint16_t y, uint16_t rows)
{
    if (vk_rt_display_present_tile(&display, pixels, 0, y, width, rows) < 0)
        return false;
    if (y == 0) hash = 2166136261u;
    for (size_t i = 0; i < (size_t)width * rows * 2; ++i)
        hash = (hash ^ ((const uint8_t *)pixels)[i]) * 16777619u;
    if (y + rows == UI_HEIGHT) {
        vk_rt_display_end_frame(&display);
        printf("frame %ux%u %08lx\n", width, UI_HEIGHT, (unsigned long)hash);
    }
    return true;
}

void vk_board_signal(uint32_t id, int32_t value)
{
    printf("signal %lu %ld\n", (unsigned long)id, (long)value);
}

int main(int argc, char **argv)
{
    if (argc != 1 && argc != 3) return EXIT_FAILURE;
    long xy[2] = {0, 0};
    for (int i = 1; i < argc; ++i) {
        char *end;
        long value = strtol(argv[i], &end, 10);
        if (end == argv[i] || *end || value < 0 || value >= (i == 1 ? UI_WIDTH : UI_HEIGHT))
            return EXIT_FAILURE;
        xy[i - 1] = value;
    }
    if (vk_rt_display_open(&display, 0) < 0) return EXIT_FAILURE;
    bool ok = display.width >= UI_WIDTH && display.height >= UI_HEIGHT && vk_board_ui_init();
    if (ok) {
        if (argc == 3) {
            vk_board_ui_touch(true, xy[0], xy[1], 10);
            vk_board_ui_touch(false, xy[0], xy[1], 35);
            ok = vk_board_ui_tick(51) && vk_board_ui_tick(260);
        }
        vk_board_ui_close();
    }
    vk_rt_display_close(&display);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
