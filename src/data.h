#ifndef DATA_H
#define DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "semphr.h"

typedef struct
{
    char     time[24];
    char     last_reboot[24];
    char     state[16];
    uint32_t people;
    char     rfids[64];
    float    temp;
    float    hum;
    uint32_t light;
    uint8_t  fan;
    uint8_t  led;
    char     relay[8];
} data_t;

extern data_t g_data;

void data_init(void);
bool data_lock(uint32_t timeout_ms);
void data_unlock(void);
bool data_to_json(char *buf, size_t len);

#endif
