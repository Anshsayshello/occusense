/* data.c - shared application state, mutex protection, and JSON serialization. */
#include "data.h"
#include <stdio.h>
#include <string.h>

/* Default telemetry values before sensors and NTP sync update them */
data_t g_data = {
    .time        = "2026-12-06T00:00:00Z",
    .last_reboot = "",
    .state       = "EMPTY",
    .people      = 0U,
    .rfids       = "",
    .alert       = false,
    .radar       = false,
    .pir         = false,
    .door        = false,
    .temp        = 0.0f,
    .hum         = 0.0f,
    .light       = 0U,
    .fan         = 0U,
    .led         = 0U,
    .relay       = "OFF",
    .power_mw    = 0U,
    .used_mwh    = 0U,
    .saved_mwh   = 0U,
    .saved_pct   = 0U
};

/* Start in automatic mode for light, fan, and power */
remote_ctrl_t g_remote = {
    .auto_light   = true,
    .auto_fan     = true,
    .auto_power   = true,
    .relay_on     = false,
    .fan_speed    = 0U,
    .indoor_light = 0U,
    .diag_asked   = false
};

diag_t g_diag = { 0 };

rfid_session_t g_sessions[MAX_RFID_SESSIONS];

/* Static FreeRTOS mutex protecting all shared structs above */
static SemaphoreHandle_t s_mtx = NULL;
static StaticSemaphore_t s_mtx_buf;

/* Initialize the shared-data mutex and clear the RFID session table. */
void data_init(void)
{
    if (NULL == s_mtx)
    {
        s_mtx = xSemaphoreCreateMutexStatic(&s_mtx_buf);
    }
    memset(g_sessions, 0, sizeof(g_sessions));
}

/* Lock shared data, waiting up to timeout_ms. Returns true if acquired. */
bool data_lock(uint32_t timeout_ms)
{
    if (NULL == s_mtx)
    {
        return true;
    }
    return (pdTRUE == xSemaphoreTake(s_mtx, pdMS_TO_TICKS(timeout_ms)));
}

/* Release the shared-data mutex. */
void data_unlock(void)
{
    if (NULL != s_mtx)
    {
        xSemaphoreGive(s_mtx);
    }
}

/* Take a thread-safe snapshot of g_data/g_remote and serialize it as telemetry JSON. */
bool data_to_json(char *buf, size_t len)
{
    if ((NULL == buf) || (0U == len))
    {
        return false;
    }

    data_t snap;
    remote_ctrl_t rc;
    if (!data_lock(100U))
    {
        return false;
    }
    snap = g_data;
    rc   = g_remote;
    data_unlock();

    /* Scale floats by 10 so snprintf doesn't need %f float-formatting support */
    int32_t temp_x10 = (int32_t)(snap.temp * 10.0f);
    int32_t hum_x10  = (int32_t)(snap.hum * 10.0f);

    /* Convert comma-separated UIDs ("AA,BB") into JSON array elements ("AA","BB") */
    char rfids_json[160] = { 0 };
    size_t r_pos = 0U;
    for (size_t i = 0U; (snap.rfids[i] != '\0') && ((r_pos + 4U) < sizeof(rfids_json)); i++)
    {
        if (',' == snap.rfids[i])
        {
            rfids_json[r_pos++] = '"';
            rfids_json[r_pos++] = ',';
            rfids_json[r_pos++] = '"';
        }
        else
        {
            rfids_json[r_pos++] = snap.rfids[i];
        }
    }
    rfids_json[r_pos] = '\0';

    char rfid_arr[168] = { 0 };
    if ('\0' != rfids_json[0])
    {
        snprintf(rfid_arr, sizeof(rfid_arr), "[\"%s\"]", rfids_json);
    }
    else
    {
        snprintf(rfid_arr, sizeof(rfid_arr), "[]");
    }

    int n = snprintf(
        buf, len,
        "{\"type\":\"telemetry\",\"time\":\"%s\",\"last_reboot\":\"%s\","
        "\"occupancy\":{\"state\":\"%s\",\"people\":%lu,\"rfids\":%s,\"alert\":%s},"
        "\"sensors\":{\"radar\":%s,\"pir\":%s,\"door\":%s},"
        "\"env\":{\"temp\":%ld.%ld,\"hum\":%ld.%ld,\"light\":%lu},"
        "\"actuators\":{\"fan\":%u,\"led\":%u,\"relay\":\"%s\",\"auto_fan\":%s,\"auto_light\":%s,\"auto_power\":%s},"
        "\"energy\":{\"power_mw\":%lu,\"used_mwh\":%lu,\"saved_mwh\":%lu,\"saved_pct\":%lu}}",
        snap.time,
        snap.last_reboot,
        snap.state,
        (unsigned long)snap.people,
        rfid_arr,
        snap.alert ? "true" : "false",
        snap.radar ? "true" : "false",
        snap.pir ? "true" : "false",
        snap.door ? "true" : "false",
        (long)(temp_x10 / 10),
        (long)((temp_x10 < 0 ? -temp_x10 : temp_x10) % 10),
        (long)(hum_x10 / 10),
        (long)((hum_x10 < 0 ? -hum_x10 : hum_x10) % 10),
        (unsigned long)snap.light,
        (unsigned int)snap.fan,
        (unsigned int)snap.led,
        snap.relay,
        rc.auto_fan ? "true" : "false",
        rc.auto_light ? "true" : "false",
        rc.auto_power ? "true" : "false",
        (unsigned long)snap.power_mw,
        (unsigned long)snap.used_mwh,
        (unsigned long)snap.saved_mwh,
        (unsigned long)snap.saved_pct
    );

    return ((n > 0) && ((size_t)n < len));
}

/* Map an RFID session enum value to its JSON status string. */
static const char *sess_state_str(sess_state_t st)
{
    switch (st)
    {
        case SESS_WAIT_IN:  return "WAIT_IN";
        case SESS_INSIDE:   return "INSIDE";
        case SESS_WAIT_OUT: return "WAIT_OUT";
        case SESS_EXITED:   return "EXITED";
        case SESS_AUTO_OUT: return "AUTO_OUT";
        default:            return "IDLE";
    }
}

/* Format a single RFID session record as a JSON string for Google Sheets logging. */
bool rfid_session_to_json(const rfid_session_t *s, char *buf, size_t len)
{
    if ((NULL == s) || (NULL == buf) || (0U == len))
    {
        return false;
    }

    int n = snprintf(
        buf, len,
        "{\"type\":\"rfid_log\",\"uid\":\"%s\","
        "\"in_time\":\"%s\",\"in_door\":%s,\"in_sensor\":%s,"
        "\"out_time\":\"%s\",\"out_door\":%s,\"out_sensor\":%s,"
        "\"status\":\"%s\"}",
        s->uid,
        s->in_time,
        s->in_door ? "true" : "false",
        s->in_sensor ? "true" : "false",
        s->out_time,
        s->out_door ? "true" : "false",
        s->out_sensor ? "true" : "false",
        sess_state_str(s->state)
    );

    return ((n > 0) && ((size_t)n < len));
}

/* Take a snapshot of g_diag and format all subsystem health flags as JSON. */
bool diag_to_json(char *buf, size_t len)
{
    if ((NULL == buf) || (0U == len))
    {
        return false;
    }

    diag_t d;
    if (!data_lock(100U))
    {
        return false;
    }
    d = g_diag;
    data_unlock();

    int n = snprintf(
        buf, len,
        "{\"type\":\"diag\",\"rfid\":%s,\"climate\":%s,\"ldr\":%s,"
        "\"radar\":%s,\"pir\":%s,\"door\":%s,"
        "\"pwm_light\":%s,\"pwm_fan\":%s,\"wifi\":%s,\"mqtt\":%s}",
        d.rfid      ? "true" : "false",
        d.climate   ? "true" : "false",
        d.ldr       ? "true" : "false",
        d.radar     ? "true" : "false",
        d.pir       ? "true" : "false",
        d.door      ? "true" : "false",
        d.pwm_light ? "true" : "false",
        d.pwm_fan   ? "true" : "false",
        d.wifi      ? "true" : "false",
        d.mqtt      ? "true" : "false"
    );

    return ((n > 0) && ((size_t)n < len));
}
