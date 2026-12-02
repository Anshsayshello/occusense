/* door.h - MC-38 magnetic door switch on D2 (P105, IRQ0) and GND.
 * Internal pull-up: magnet near = switch closed = LOW; door open = HIGH.
 */
#ifndef DOOR_H
#define DOOR_H

#include <stdbool.h>
#include <stdint.h>

void     door_init(void);           /* read starting level, enable the interrupt  */
bool     door_update(void);         /* re-read the pin; true if open/closed changed */
bool     door_open(void);           /* door is open                                 */
uint32_t door_hold_left_ms(void);   /* UINT32_MAX: the door has no hold time        */

#endif /* DOOR_H */
