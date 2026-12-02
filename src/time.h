#ifndef APP_TIME_H
#define APP_TIME_H

#include <stdbool.h>
#include <stdint.h>

void time_init(int32_t tz_sec);
bool time_sync(void);
void time_tick(uint32_t sec);
void time_print(void);

#endif
