/* data.h - thread-safe shared state, remote control settings, diagnostics, and JSON formatters.
 * All threads read/write g_data, g_remote, g_diag, and g_sessions under data_lock()/data_unlock().
 */
#ifndef DATA_H
#define DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "FreeRTOS.h"
#include "semphr.h"

#define MAX_RFID_SESSIONS (8U)   /* max concurrent tracked RFID badge sessions */

/* Lifecycle states for an RFID badge visit (tap in -> inside -> tap out / auto-out). */
typedef enum
{
    SESS_IDLE = 0,               /* slot is empty / unused                                */
    SESS_WAIT_IN,                /* tapped in; watching door/motion during grace window   */
    SESS_INSIDE,                 /* person confirmed inside                               */
    SESS_WAIT_OUT,               /* tapped out; watching door/absence during grace window */
    SESS_EXITED,                 /* exited normally, ready to upload and clear            */
    SESS_AUTO_OUT                /* auto-closed after room stayed empty for too long      */
} sess_state_t;

/* Per-badge visit record used to log entry/exit verification to Google Sheets. */
typedef struct
{
    char         uid[21];        /* hex UID string (up to 10 bytes = 20 chars + NUL)      */
    char         in_time[24];    /* ISO-8601 timestamp when badge tapped in               */
    bool         in_door;        /* true if door opened during the entry grace window     */
    bool         in_sensor;      /* true if radar/PIR saw motion during entry grace       */
    char         out_time[24];   /* ISO-8601 timestamp when badge tapped out / auto-out   */
    bool         out_door;       /* true if door opened during the exit grace window      */
    bool         out_sensor;     /* true if room cleared/vacated during exit grace        */
    sess_state_t state;          /* current session state                                 */
    TickType_t   tap_tick;       /* FreeRTOS tick when the last tap happened              */
    uint8_t      rev;            /* incremented on each uploadable update to avoid races  */
    bool         sent_ok;        /* true once the latest state has been posted to Sheets  */
} rfid_session_t;

/* Live room telemetry snapshot published over MQTT and HTTP. */
typedef struct
{
    char     time[24];           /* current ISO-8601 time                                 */
    char     last_reboot[24];    /* ISO-8601 time of first NTP sync after boot            */
    char     state[16];          /* occupancy state name ("EMPTY", "OCCUPIED", etc.)      */
    uint32_t people;             /* number of RFID badges currently signed in             */
    char     rfids[64];          /* comma-separated list of signed-in UIDs                */
    bool     alert;              /* true when room is OCCUPIED but 0 RFID badges inside   */
    bool     radar;              /* mmWave radar presence flag                            */
    bool     pir;                /* PIR motion flag                                       */
    bool     door;               /* magnetic door open flag                               */
    float    temp;               /* temperature in deg C                                  */
    float    hum;                /* relative humidity in %                                */
    uint32_t light;              /* ambient light level (0..100 %)                        */
    uint8_t  fan;                /* current fan PWM duty (0..100 %)                       */
    uint8_t  led;                /* current light LED PWM duty (0..100 %)                 */
    char     relay[8];           /* auxiliary relay state ("ON" or "OFF")                 */
    uint32_t power_mw;           /* estimated instantaneous power draw in mW              */
    uint32_t used_mwh;           /* estimated cumulative energy used in mWh               */
    uint32_t saved_mwh;          /* estimated energy saved vs always-on baseline in mWh   */
    uint32_t saved_pct;          /* percentage of energy saved (0..100 %)                 */
} data_t;

/* Remote control overrides received from MQTT commands. */
typedef struct
{
    bool    auto_light;          /* true = auto-dim light from LDR + occupancy            */
    bool    auto_fan;            /* true = auto-control fan from temperature/humidity     */
    bool    auto_power;          /* true = auto-turn off relay & restore auto on EMPTY    */
    bool    relay_on;            /* manual relay state ("ON"/"OFF")                       */
    uint8_t fan_speed;           /* manual fan speed (0..100 %) when auto_fan is false    */
    uint8_t indoor_light;        /* manual light level (0..100 %) when auto_light false   */
    bool    diag_asked;          /* set when dashboard requests a diagnostics packet      */
} remote_ctrl_t;

/* Hardware / connectivity health flags reported in diagnostics JSON. */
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

void data_init(void);                                                    /* create mutex & clear sessions   */
bool data_lock(uint32_t timeout_ms);                                     /* acquire shared-data mutex       */
void data_unlock(void);                                                  /* release shared-data mutex       */
bool data_to_json(char *buf, size_t len);                                /* format telemetry as JSON        */
bool rfid_session_to_json(const rfid_session_t *s, char *buf, size_t len); /* format RFID log as JSON       */
bool diag_to_json(char *buf, size_t len);                                /* format health flags as JSON     */

#endif
