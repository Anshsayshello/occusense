/* door.c - magnetic door switch input. See door.h. */
#include "door.h"
#include "sensor_input.h"

static sensor_input_t g_door =
{
    .name        = "DOOR",
    .pin         = BSP_IO_PORT_01_PIN_05,   /* D2, pull-up enabled in FSP */
    .p_irq       = &g_door_irq,             /* IRQ0, both edges */
    .hold_low_ms = 0U,
    .enabled     = true,
};

void     door_init(void)         { sensor_input_start(&g_door); }
bool     door_update(void)       { return sensor_input_update(&g_door); }
bool     door_open(void)         { return sensor_input_high(&g_door); }
uint32_t door_hold_left_ms(void) { return sensor_input_hold_left(&g_door); }
