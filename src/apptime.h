/* apptime.h - software wall-clock synced via the Wi-Fi module's SNTP service.
 * Keeps g_data.time and g_data.last_reboot updated in ISO-8601 format.
 */
#ifndef APP_TIME_H
#define APP_TIME_H

#include <stdbool.h>
#include <stdint.h>

void time_init(int32_t tz_sec);   /* set timezone offset (seconds from UTC) and reset sync state */
bool time_sync(void);             /* fetch current time from NTP over Wi-Fi AT commands         */
void time_tick(uint32_t sec);     /* advance the local software clock by 'sec' seconds           */
void time_print(void);            /* print current time, reboot time, and sync flag to RTT       */

#endif
