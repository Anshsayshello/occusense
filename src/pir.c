/* pir.c - PIR motion input. See pir.h. */
#include "pir.h"
#include "sensor_input.h"

static sensor_input_t g_pir =
{
    .name        = "PIR",
    .pin         = BSP_IO_PORT_04_PIN_08,   /* D3 */
    .p_irq       = &g_pir_irq,              /* IRQ7, both edges */
    .hold_low_ms = 0U,                      /* the module already holds HIGH for ~8 s */
    .enabled     = true,
};

void     pir_init(void)         { sensor_input_start(&g_pir); }
bool     pir_update(void)       { return sensor_input_update(&g_pir); }
bool     pir_motion(void)       { return sensor_input_high(&g_pir); }
uint32_t pir_hold_left_ms(void) { return sensor_input_hold_left(&g_pir); }
