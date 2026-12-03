 #include "sheets.h"
#include "data.h"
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

bool sheets_post(void)
{
    static char json[384] = { 0 };
    if (!data_to_json(json, sizeof(json)))
    {
        SEGGER_RTT_printf(0, "[SHEETS] JSON overflow\r\n");
        return false;
    }

    static char cmd[600] = { 0 };
    static char rx[256]  = { 0 };

    int n = snprintf(cmd, sizeof(cmd), "AT+NWHTC=%s,post,'%s'\r\n", s_url, json);
    if ((n <= 0) || ((size_t)n >= sizeof(cmd)))
    {
        SEGGER_RTT_printf(0, "[SHEETS] CMD overflow\r\n");
        return false;
    }

    bool ok = wifi_send_at(cmd, "OK", 10000U, rx, sizeof(rx));
    vTaskDelay(pdMS_TO_TICKS(1000));
    if (!ok)                                       /* print failures only: success every 5 s is noise */
    {
        SEGGER_RTT_printf(0, "[SHEETS] ERR RX='%s'\r\n", rx);
    }
    return ok;
}
