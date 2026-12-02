/* radar.h - Waveshare S3KM1110 24 GHz mmWave radar, OT2 presence output on D9 (P403, IRQ14).
 * Detects people even when still (breathing / micro-motion). Powered from 3V3.
 */
#ifndef RADAR_H
#define RADAR_H

#include <stdbool.h>
#include <stdint.h>

void     radar_init(void);          /* read starting level, enable the interrupt              */
bool     radar_update(void);        /* re-read the pin; true if presence changed (confirmed)   */
bool     radar_present(void);       /* someone detected (after the 2 s absent hold)            */
uint32_t radar_hold_left_ms(void);  /* ms until a pending "absent" is confirmed, UINT32_MAX if none */

#endif /* RADAR_H */
