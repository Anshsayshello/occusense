#ifndef DATA_H
#define DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "semphr.h"

#define MAX_RFID_SESSIONS (8U)

typedef enum
{
    SESS_IDLE = 0,
    SESS_WAIT_IN,
    SESS_INSIDE,
    SESS_WAIT_OUT,
    SESS_EXITED,
    SESS_AUTO_OUT
} sess_state_t;

typedef struct
{
    char         uid[21];
    char         in_time[24];
    bool         in_door;
    bool         in_sensor;
    char         out_time[24];
    bool         out_door;
    bool         out_sensor;
    sess_state_t state;
    TickType_t   tap_tick;
    uint8_t      rev;
    bool         sent_ok;
} rfid_session_t;

typedef struct
{
    char     time[24];
    char     last_reboot[24];
    char     state[16];
    uint32_t people;
    char     rfids[64];
    bool     alert;
    bool     radar;
    bool     pir;
    bool     door;
    float    temp;
    float    hum;
    uint32_t light;
    uint8_t  fan;
    uint8_t  led;
    char     relay[8];
    uint32_t power_mw;
    uint32_t used_mwh;
    uint32_t saved_mwh;
    uint32_t saved_pct;
} data_t;

typedef struct
{
    bool    auto_light;
    bool    auto_fan;
    bool    auto_power;
    bool    relay_on;
    uint8_t fan_speed;
    uint8_t indoor_light;
    bool    diag_asked;
} remote_ctrl_t;

typedef struct
{
    bool rfid;
    bool climate;
    bool ldr;
    bool radar;
    bool pir;
    bool door;
    bool pwm_light;
    bool pwm_fan;
    bool wifi;
    bool mqtt;
} diag_t;

extern data_t g_data;
extern remote_ctrl_t g_remote;
extern diag_t g_diag;
extern rfid_session_t g_sessions[MAX_RFID_SESSIONS];

void data_init(void);
bool data_lock(uint32_t timeout_ms);
void data_unlock(void);
bool data_to_json(char *buf, size_t len);
bool rfid_session_to_json(const rfid_session_t *s, char *buf, size_t len);
bool diag_to_json(char *buf, size_t len);

#endif
