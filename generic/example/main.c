/* Synchronous display smoke test. Replace only the sink and event source. */
#include "vk_board_app.h"
#include <ui_bundle.h>
#include <stdio.h>

static unsigned next_row;
static uint32_t hash;

bool vk_board_present(const uint16_t *pixels, uint16_t width, uint16_t y, uint16_t rows)
{
    if (!pixels || width != UI_WIDTH || y != next_row || !rows || y + rows > UI_HEIGHT)
        return false;

    /* On hardware, write these RGB565 rows to the panel before returning. */
    if (y == 0) hash = 2166136261u;
    for (size_t i = 0; i < (size_t)width * rows * 2; ++i)
        hash = (hash ^ ((const uint8_t *)pixels)[i]) * 16777619u;
    next_row = y + rows;
    if (next_row == UI_HEIGHT) {
        printf("frame %ux%u %08lx\n", width, UI_HEIGHT, (unsigned long)hash);
        next_row = 0;
    }
    return true;
}

void vk_board_signal(uint32_t id, int32_t value)
{
    printf("signal %lu %ld\n", (unsigned long)id, (long)value);
}

int main(void)
{
    if (!vk_board_ui_init()) return 1;
    /* A tap on the bundled thermostat. Use panel events and a monotonic clock
       in the firmware loop. No application behavior lives in the driver. */
    vk_board_ui_touch(true, 20, 20, 10);
    vk_board_ui_touch(false, 20, 20, 35);
    bool ok = vk_board_ui_tick(51) && vk_board_ui_tick(260);
    vk_board_ui_close();
    return ok ? 0 : 1;
}
