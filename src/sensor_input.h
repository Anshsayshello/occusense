/* sensor_input.h - shared engine for the digital presence sensors (radar, PIR, door).
 *
 * Each sensor module (radar.c, pir.c, door.c) owns one sensor_input_t describing
 * its pin and interrupt. This engine does the common work:
 *   - reads the pin and reports only CONFIRMED level changes
 *   - optional LOW hold time (a LOW must last hold_low_ms before it counts),
 *     so a flickering signal does not register as "gone"
 *   - the interrupt callback, and waiting/debouncing for the next interrupt
 *
 * All sensors are read from occup_thread only.
 */
#ifndef SENSOR_INPUT_H
#define SENSOR_INPUT_H

#include "occup_thread.h"

typedef struct
{
    /* Set by the sensor module */
    const char *                    name;          /* for RTT messages, e.g. "RADAR"            */
    bsp_io_port_pin_t               pin;
    external_irq_instance_t const * p_irq;         /* FSP external IRQ on that pin              */
    uint32_t                        hold_low_ms;   /* 0 = report LOW at once                    */
    bool                            enabled;

    /* Managed by the engine */
    bsp_io_level_t                  level;         /* last confirmed level                      */
    bool                            low_pending;   /* went LOW, waiting for hold_low_ms         */
    uint32_t                        low_since;     /* when it went LOW (ms)                     */
} sensor_input_t;

void     sensor_input_start(sensor_input_t * p_in);           /* read start level, enable IRQ        */
bool     sensor_input_update(sensor_input_t * p_in);          /* true if the confirmed level changed */
bool     sensor_input_high(sensor_input_t const * p_in);      /* confirmed level is HIGH (and enabled) */
uint32_t sensor_input_hold_left(sensor_input_t const * p_in); /* ms until a pending LOW is confirmed, UINT32_MAX if none */

/* Sleep until any sensor interrupt (or the timeout), then debounce.
 * Returns true if woken by an interrupt. */
bool     sensor_wait_event(TickType_t timeout);

#endif /* SENSOR_INPUT_H */
