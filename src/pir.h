/* pir.h - HC-SR505 PIR motion sensor, OUT on D3 (P408, IRQ7).
 * Power from 5V (needs 4.5 V or more); output is 3.3 V, safe for the pin.
 * HIGH for about 8 s after the last movement. Does NOT see a person sitting still.
 */
#ifndef PIR_H
#define PIR_H

#include <stdbool.h>
#include <stdint.h>

void     pir_init(void);            /* read starting level, enable the interrupt  */
bool     pir_update(void);          /* re-read the pin; true if motion changed     */
bool     pir_motion(void);          /* motion detected                             */
uint32_t pir_hold_left_ms(void);    /* UINT32_MAX: the PIR has no hold time        */

#endif /* PIR_H */
