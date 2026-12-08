#include "sheets.h"
#include "wifi_mqtt.h"
#include "SEGGER_RTT.h"
#include <stdio.h>

static char s_url[192] = "http://example.com/telemetry";

void sheets_init(const char *url)
{
    if ((NULL != url) && ('\0' != url[0]))
    {
        snprintf(s_url, sizeof(s_url), "%s", url);
    }
}

static bool post_raw_json(const char *json)
{
    static char cmd[768] = { 0 };
    static char rx[256]  = { 0 };

    int n = snprintf(cmd, sizeof(cmd), "AT+NWHTC=%s,post,'%s'\r\n", s_url, json);
    if ((n <= 0) || ((size_t)n >= sizeof(cmd)))
    {
        SEGGER_RTT_printf(0, "[SHEETS] CMD overflow\r\n");
        return false;
    }

    bool ok = wifi_send_at(cmd, "OK", 10000U, rx, sizeof(rx));
    vTaskDelay(pdMS_TO_TICKS(500));
    if (!ok)
    {
        SEGGER_RTT_printf(0, "[SHEETS] ERR RX='%s'\r\n", rx);
    }
    return ok;
}

bool sheets_post(void)
{
    static char json[512] = { 0 };
    if (!data_to_json(json, sizeof(json)))
    {
        SEGGER_RTT_printf(0, "[SHEETS] Telemetry JSON overflow\r\n");
        return false;
    }
    return post_raw_json(json);
}

bool sheets_post_rfid(const rfid_session_t *s)
{
    static char json[320] = { 0 };
    if (!rfid_session_to_json(s, json, sizeof(json)))
    {
        SEGGER_RTT_printf(0, "[SHEETS] RFID JSON overflow\r\n");
        return false;
    }
    return post_raw_json(json);
}
