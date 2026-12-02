/* energy.h - public interface of energy_thread (light sensing, load control, energy estimate).
 *
 * energy_thread owns the ADC (LDR on A0) and the two PWM outputs:
 *   D10 (P301, GPT4 B): "light" LED  - stands in for the room light
 *   D5  (P409, GPT1 A): "fan" LED    - stands in for the ceiling fan
 * Other threads (e.g. comms_thread for MQTT) call these getters; only
 * energy_thread writes the values.
 *
 * Energy is ESTIMATED, not measured: each load's rated power x its PWM duty
 * x time. The baseline is a conventional room with both loads always at 100 %.
 */
#ifndef ENERGY_H
#define ENERGY_H

#include <stdint.h>
#include <stdbool.h>

bool     energy_light_fitted(void);    /* false until an LDR is wired to A0               */
uint32_t energy_light_percent(void);   /* ambient light 0..100 % (0 if no LDR)            */
uint32_t energy_light_duty(void);      /* light LED brightness 0..100 %                   */
uint32_t energy_fan_duty(void);        /* fan LED "speed" 0..100 %                        */
uint32_t energy_power_mw(void);        /* estimated power drawn right now, in mW          */
uint32_t energy_used_mwh(void);        /* estimated energy used since boot, in mWh        */
uint32_t energy_saved_mwh(void);       /* saved vs both loads always on, in mWh           */
uint32_t energy_saved_percent(void);   /* saved / always-on energy, 0..100 %              */

#endif /* ENERGY_H */
