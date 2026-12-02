#include "data.h"
#include <stdio.h>
#include <string.h>

data_t g_data = {
    .time        = "2026-11-28T00:00:00Z",
    .last_reboot = "",
    .state       = "Empty",
    .people      = 0U,
    .rfids       = "",
    .temp        = 0.0f,
    .hum         = 0.0f,
    .light       = 0U,
    .fan         = 0U,
    .led         = 0U,
    .relay       = "OFF"
};

static SemaphoreHandle_t s_mtx = NULL;
static StaticSemaphore_t s_mtx_buf;

void data_init(void)
{
    if (NULL == s_mtx)
    {
        s_mtx = xSemaphoreCreateMutexStatic(&s_mtx_buf);
    }
}


bool data_lock(uint32_t timeout_ms)
{
    if (NULL == s_mtx)
    {
        return true;
    }
    return (pdTRUE == xSemaphoreTake(s_mtx, pdMS_TO_TICKS(timeout_ms)));
}

void data_unlock(void)
{
    if (NULL != s_mtx)
    {
        xSemaphoreGive(s_mtx);
    }
}

bool data_to_json(char *buf, size_t len)
{
    if ((NULL == buf) || (0U == len))
    {
        return false;
    }

    data_t snap;
    if (!data_lock(100U))
    {
        return false;
    }
    snap = g_data;
    data_unlock();

    int32_t temp_x10 = (int32_t)(snap.temp * 10.0f);
    int32_t hum_x10  = (int32_t)(snap.hum  * 10.0f);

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

    int n = 0;
    if ('\0' != rfids_json[0])
    {
        n = snprintf(buf, len,
                     "{\"time\":\"%s\",\"last_reboot\":\"%s\","
                     "\"occupancy\":{\"state\":\"%s\",\"people\":%lu,\"rfids\":[\"%s\"]},"
                     "\"env\":{\"temp\":%ld.%ld,\"hum\":%ld.%ld,\"light\":%lu},"
                     "\"actuators\":{\"fan\":%u,\"led\":%u,\"relay\":\"%s\"}}",
                     snap.time,
                     snap.last_reboot,
                     snap.state,
                     (unsigned long)snap.people,
                     rfids_json,
                     (long)(temp_x10 / 10),
                     (long)((temp_x10 < 0 ? -temp_x10 : temp_x10) % 10),
                     (long)(hum_x10 / 10),
                     (long)((hum_x10 < 0 ? -hum_x10 : hum_x10) % 10),
                     (unsigned long)snap.light,
                     (unsigned int)snap.fan,
                     (unsigned int)snap.led,
                     snap.relay);
    }
    else
    {
        n = snprintf(buf, len,
                     "{\"time\":\"%s\",\"last_reboot\":\"%s\","
                     "\"occupancy\":{\"state\":\"%s\",\"people\":%lu,\"rfids\":[]},"
                     "\"env\":{\"temp\":%ld.%ld,\"hum\":%ld.%ld,\"light\":%lu},"
                     "\"actuators\":{\"fan\":%u,\"led\":%u,\"relay\":\"%s\"}}",
                     snap.time,
                     snap.last_reboot,
                     snap.state,
                     (unsigned long)snap.people,
                     (long)(temp_x10 / 10),
                     (long)((temp_x10 < 0 ? -temp_x10 : temp_x10) % 10),
                     (long)(hum_x10 / 10),
                     (long)((hum_x10 < 0 ? -hum_x10 : hum_x10) % 10),
                     (unsigned long)snap.light,
                     (unsigned int)snap.fan,
                     (unsigned int)snap.led,
                     snap.relay);
    }

    return ((n > 0) && ((size_t)n < len));
}
