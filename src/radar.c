/* radar.c - mmWave radar presence input. See radar.h. */
#include "radar.h"
#include "sensor_input.h"

#define RADAR_HOLD_MS  (2000U)   /* OT2 must stay LOW this long before "absent" is believed */

static sensor_input_t g_radar =
{
    .name        = "RADAR",
    .pin         = BSP_IO_PORT_04_PIN_03,   /* D9 */
    .p_irq       = &g_radar_irq,            /* IRQ14, both edges */
    .hold_low_ms = RADAR_HOLD_MS,
    .enabled     = true,
};

void     radar_init(void)         { sensor_input_start(&g_radar); }
bool     radar_update(void)       { return sensor_input_update(&g_radar); }
bool     radar_present(void)      { return sensor_input_high(&g_radar); }
uint32_t radar_hold_left_ms(void) { return sensor_input_hold_left(&g_radar); }
