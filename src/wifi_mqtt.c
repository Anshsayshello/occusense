/* wifi_mqtt.c - DA16600 Wi-Fi & MQTT AT-command driver.
 *
 * Sends AT commands over UART0 to connect to Wi-Fi, connect to an MQTT broker,
 * publish telemetry/diagnostics, and parse incoming JSON control commands.
 */
#include "wifi_mqtt.h"
#include "data.h"
#include "SEGGER_RTT.h"
#include <stdio.h>
#include <string.h>

#define RX_BUF_LEN           512U      /* buffer for AT command responses                  */
#define MQTT_MSG_BUF_LEN     384U      /* buffer for an incoming +NWMQMS line              */
#define TELEMETRY_TIMEOUT_MS 300000U   /* pause live MQTT telemetry after 5 min of no cmds */
#define CMD_BUF_LEN          640U      /* buffer for outgoing AT command strings           */

#define MQTT_BROKER          "broker.hivemq.com"
#define MQTT_PORT            "1883"

#define WIFI_VERBOSE         (0)       /* set to 1 to log every AT TX/RX to RTT            */

/* Default configuration (overridden by wifi_init) */
static wifi_cfg_t s_cfg = {
    .ssid        = "MeowPhone",
    .pass        = "12345678",
    .topic       = "occusense/telemetry",
    .cmd_topic   = "occusense/cmd",
    .diag_topic  = "occusense/diagnostics",
    .device_pass = "occusense123"
};

/* UART/AT command state */
static volatile bool s_tx_done = false;
static volatile bool s_wifi_ok = false;
static volatile bool s_mqtt_ok = false;
static char s_rx[RX_BUF_LEN];
static volatile uint16_t s_rx_idx = 0U;
static char s_cmd[CMD_BUF_LEN];
static char s_pub_json[512];

/* Line assembly buffer used by the UART RX ISR to catch async "+NWMQMS" MQTT messages */
static char s_line[MQTT_MSG_BUF_LEN];
static volatile uint16_t s_line_idx = 0U;
static char s_mqtt_rx[MQTT_MSG_BUF_LEN];
static volatile bool s_mqtt_rx_ready = false;

/* On-demand MQTT telemetry window (activated whenever a valid dashboard command arrives) */
static TickType_t s_last_cmd_tick = 0U;
static bool s_telemetry_active = false;

static void log_state(const char *tag)
{
    SEGGER_RTT_printf(0, "[%s] wifi=%s mqtt=%s\r\n",
                      tag,
                      s_wifi_ok ? "1" : "0",
                      s_mqtt_ok ? "1" : "0");
}

/* Transmit an AT command over UART0 and wait up to 'ms' ms for 'expect' (or "ERROR"). */
static bool send_expect(const char *cmd, const char *expect, uint32_t ms)
{
    if ((NULL == cmd) || (NULL == expect))
    {
        return false;
    }

    memset(s_rx, 0, sizeof(s_rx));
    s_rx_idx  = 0U;
    s_tx_done = false;

    if (WIFI_VERBOSE)
    {
        SEGGER_RTT_printf(0, "[TX] %s", cmd);
    }

    if (FSP_SUCCESS != R_SCI_UART_Write(&g_uart0_ctrl, (const uint8_t *)cmd, (uint32_t)strlen(cmd)))
    {
        SEGGER_RTT_printf(0, "[ERR] UART write failed\r\n");
        return false;
    }

    /* Wait for UART DMA/ISR to finish sending all bytes */
    uint32_t t = 0U;
    while (!s_tx_done && (t < 500U))
    {
        vTaskDelay(pdMS_TO_TICKS(1));
        t++;
    }
    if (!s_tx_done)
    {
        SEGGER_RTT_printf(0, "[ERR] TX timeout\r\n");
        return false;
    }

    /* Poll the RX buffer until the expected token or ERROR arrives */
    uint32_t elapsed = 0U;
    while (elapsed < ms)
    {
        if (NULL != strstr(s_rx, expect))
        {
            if (WIFI_VERBOSE)
            {
                SEGGER_RTT_printf(0, "[RX] %s\r\n", s_rx);
            }
            return true;
        }
        if (NULL != strstr(s_rx, "ERROR"))
        {
            SEGGER_RTT_printf(0, "[ERR] RX='%s'\r\n", s_rx);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
        elapsed += 20U;
    }

    SEGGER_RTT_printf(0, "[TIMEOUT] RX='%s'\r\n", (s_rx_idx > 0U) ? s_rx : "<empty>");
    return false;
}

/* Save Wi-Fi/MQTT settings and reset internal driver flags. */
void wifi_init(const wifi_cfg_t *cfg)
{
    if (NULL != cfg)
    {
        if (NULL != cfg->ssid)        { s_cfg.ssid        = cfg->ssid; }
        if (NULL != cfg->pass)        { s_cfg.pass        = cfg->pass; }
        if (NULL != cfg->topic)       { s_cfg.topic       = cfg->topic; }
        if (NULL != cfg->cmd_topic)   { s_cfg.cmd_topic   = cfg->cmd_topic; }
        if (NULL != cfg->diag_topic)  { s_cfg.diag_topic  = cfg->diag_topic; }
        if (NULL != cfg->device_pass) { s_cfg.device_pass = cfg->device_pass; }
    }

    s_tx_done          = false;
    s_wifi_ok          = false;
    s_mqtt_ok          = false;
    s_rx_idx           = 0U;
    s_rx[0]            = '\0';
    s_line_idx         = 0U;
    s_mqtt_rx_ready    = false;
    s_telemetry_active = false;
}

/* UART0 interrupt callback: signals TX done and captures RX bytes + async MQTT lines. */
void wifi_uart_cb(uart_callback_args_t *p_args)
{
    if (NULL == p_args)
    {
        return;
    }

    if (UART_EVENT_TX_COMPLETE == p_args->event)
    {
        s_tx_done = true;
    }
    else if (UART_EVENT_RX_CHAR == p_args->event)
    {
        char c = (char)p_args->data;

        /* Append character to the active AT command response buffer */
        if (s_rx_idx < (sizeof(s_rx) - 1U))
        {
            s_rx[s_rx_idx++] = c;
            s_rx[s_rx_idx]   = '\0';
        }

        /* Also collect complete lines to detect unsolicited MQTT messages (+NWMQMS) */
        if (('\r' == c) || ('\n' == c))
        {
            if (s_line_idx > 0U)
            {
                s_line[s_line_idx] = '\0';
                if (!s_mqtt_rx_ready && (NULL != strstr(s_line, "+NWMQMS")))
                {
                    memcpy(s_mqtt_rx, s_line, (size_t)s_line_idx + 1U);
                    s_mqtt_rx_ready = true;
                }
                s_line_idx = 0U;
            }
        }
        else if (s_line_idx < (sizeof(s_line) - 1U))
        {
            s_line[s_line_idx++] = c;
        }
    }
}

/* Public wrapper around send_expect() that optionally copies the raw response into rx. */
bool wifi_send_at(const char *cmd, const char *expect, uint32_t ms, char *rx, size_t rx_len)
{
    bool ok = send_expect(cmd, expect, ms);
    if ((NULL != rx) && (rx_len > 0U))
    {
        snprintf(rx, rx_len, "%s", s_rx);
    }
    return ok;
}

/* Check whether the DA16600 is currently associated with a Wi-Fi AP. */
bool wifi_is_ok(void)
{
    s_wifi_ok = send_expect("AT+WFSTA\r\n", "+WFSTA:1", 2000U);
    if (!s_wifi_ok)
    {
        s_mqtt_ok = false; /* MQTT cannot stay up without Wi-Fi */
    }
    return s_wifi_ok;
}

/* Wake the AT interface, disable echo, and join the configured Wi-Fi network if needed. */
bool wifi_connect(void)
{
    s_wifi_ok = false;
    s_mqtt_ok = false;
    log_state("WIFI_INIT");

    if (!send_expect("AT\r\n", "OK", 1000U))
    {
        return false;
    }

    (void)send_expect("ATE0\r\n", "OK", 1000U); /* turn off command echo */

    /* Return early if the module already auto-reconnected */
    if (send_expect("AT+WFSTA\r\n", "+WFSTA:1", 2000U))
    {
        s_wifi_ok = true;
        log_state("WIFI_OK");
        return true;
    }

    (void)send_expect("AT+WFMODE=0\r\n", "OK", 2000U); /* station mode */
    snprintf(s_cmd, sizeof(s_cmd), "AT+WFJAPA=%s,%s\r\n", s_cfg.ssid, s_cfg.pass);

    if (send_expect(s_cmd, "+WFJAP:1", 15000U))
    {
        s_wifi_ok = true;
        log_state("WIFI_OK");
        return true;
    }

    log_state("WIFI_FAIL");
    return false;
}

/* Configure MQTT broker, publish/subscribe topics, and open the MQTT client connection. */
bool mqtt_connect(void)
{
    s_mqtt_ok = false;

    (void)send_expect("AT+NWMQCL=0\r\n", "OK", 3000U); /* disconnect cleanly first */

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQBR=%s,%s\r\n", MQTT_BROKER, MQTT_PORT);
    (void)send_expect(s_cmd, "OK", 3000U);

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQTP=%s\r\n", s_cfg.topic);
    (void)send_expect(s_cmd, "OK", 3000U);

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQTS=1,%s\r\n", s_cfg.cmd_topic);
    (void)send_expect(s_cmd, "OK", 3000U);

    if (send_expect("AT+NWMQCL=1\r\n", "+NWMQCL:1", 10000U))
    {
        s_mqtt_ok = true;
        log_state("MQTT_OK");
        return true;
    }

    log_state("MQTT_FAIL");
    return false;
}

/* Ensure both Wi-Fi and MQTT are connected, reconnecting whichever dropped. */
bool mqtt_ensure(void)
{
    if (!wifi_is_ok())
    {
        if (!wifi_connect())
        {
            return false;
        }
        return mqtt_connect();
    }

    if (!s_mqtt_ok)
    {
        return mqtt_connect();
    }

    return true;
}

/* Publish a string payload to the telemetry topic (falls back to default topic syntax). */
bool mqtt_pub(const char *msg)
{
    if ((NULL == msg) || !s_mqtt_ok)
    {
        return false;
    }

    int n = snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQMSG='%s',%s\r\n", msg, s_cfg.topic);
    if ((n <= 0) || ((size_t)n >= sizeof(s_cmd)))
    {
        SEGGER_RTT_printf(0, "[MQTT] CMD overflow (%d)\r\n", n);
        return false;
    }

    if (send_expect(s_cmd, "OK", 5000U))
    {
        return true;
    }

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQMSG='%s'\r\n", msg);
    return send_expect(s_cmd, "OK", 5000U);
}

/* Serialize g_data into JSON and publish it over MQTT. */
bool mqtt_pub_data(void)
{
    if (!data_to_json(s_pub_json, sizeof(s_pub_json)))
    {
        SEGGER_RTT_printf(0, "[MQTT] Telemetry JSON overflow\r\n");
        return false;
    }
    return mqtt_pub(s_pub_json);
}

/* Serialize g_diag into JSON and publish it to the diagnostics topic. */
bool mqtt_pub_diag(void)
{
    if (!s_mqtt_ok)
    {
        return false;
    }

    if (!diag_to_json(s_pub_json, sizeof(s_pub_json)))
    {
        return false;
    }

    const char *topic = (NULL != s_cfg.diag_topic) ? s_cfg.diag_topic : "occusense/diagnostics";
    int n = snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQMSG='%s',%s\r\n", s_pub_json, topic);
    if ((n <= 0) || ((size_t)n >= sizeof(s_cmd)))
    {
        return false;
    }

    return send_expect(s_cmd, "OK", 5000U);
}

/* Tiny JSON helper: extract a quoted string value for "key". */
static bool json_get_str(const char *json, const char *key, char *out, size_t out_len)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);

    const char *p = strstr(json, pat);
    if (NULL == p) { return false; }

    p = strchr(p + strlen(pat), ':');
    if (NULL == p) { return false; }
    p++;

    while ((' ' == *p) || ('\t' == *p)) { p++; }
    if ('"' != *p) { return false; }
    p++;

    const char *end = strchr(p, '"');
    if (NULL == end) { return false; }

    size_t len = (size_t)(end - p);
    if (len >= out_len) { len = out_len - 1U; }
    memcpy(out, p, len);
    out[len] = '\0';
    return true;
}

/* Tiny JSON helper: parse true/false or "on"/"off" ("ON"/"OFF") for "key". */
static bool json_get_bool_or_onoff(const char *json, const char *key, bool *out)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);

    const char *p = strstr(json, pat);
    if (NULL == p) { return false; }

    p = strchr(p + strlen(pat), ':');
    if (NULL == p) { return false; }
    p++;

    while ((' ' == *p) || ('\t' == *p)) { p++; }

    if (0 == strncmp(p, "true", 4U))
    {
        *out = true;
        return true;
    }
    if (0 == strncmp(p, "false", 5U))
    {
        *out = false;
        return true;
    }
    if ('"' == *p)
    {
        p++;
        if ((0 == strncmp(p, "on\"", 3U)) || (0 == strncmp(p, "ON\"", 3U)))
        {
            *out = true;
            return true;
        }
        if ((0 == strncmp(p, "off\"", 4U)) || (0 == strncmp(p, "OFF\"", 4U)))
        {
            *out = false;
            return true;
        }
    }

    return false;
}

/* Tiny JSON helper: parse an integer 0..100 (clamped) for "key". */
static bool json_get_u8(const char *json, const char *key, uint8_t *out)
{
    char pat[32];
    snprintf(pat, sizeof(pat), "\"%s\"", key);

    const char *p = strstr(json, pat);
    if (NULL == p) { return false; }

    p = strchr(p + strlen(pat), ':');
    if (NULL == p) { return false; }
    p++;

    while ((' ' == *p) || ('\t' == *p)) { p++; }

    int val = 0;
    if (1 != sscanf(p, "%d", &val)) { return false; }
    if (val < 0)   { val = 0; }
    if (val > 100) { val = 100; }
    *out = (uint8_t)val;
    return true;
}

/* If an MQTT command arrived, verify its password and apply its settings to g_remote. */
bool mqtt_poll_cmd(void)
{
    if (!s_mqtt_rx_ready)
    {
        return false;
    }

    char msg[MQTT_MSG_BUF_LEN];
    memcpy(msg, s_mqtt_rx, sizeof(msg));
    s_mqtt_rx_ready = false;

    SEGGER_RTT_printf(0, "[MQTT RX] %s\r\n", msg);

    /* Skip the "+NWMQMS:..." prefix and locate the JSON object */
    const char *json = strchr(msg, '{');
    if (NULL == json)
    {
        return false;
    }

    /* Reject commands without a matching device password */
    char pass[32] = { 0 };
    bool has_pass = json_get_str(json, "pass", pass, sizeof(pass)) ||
                    json_get_str(json, "password", pass, sizeof(pass));
    if (!has_pass || (0 != strcmp(pass, s_cfg.device_pass)))
    {
        SEGGER_RTT_printf(0, "[CMD] Rejected: bad password\r\n");
        return false;
    }

    bool flag = false;
    uint8_t num = 0U;

    if (data_lock(100U))
    {
        /* When switching from auto to manual, seed manual target with current PWM duty */
                if (json_get_bool_or_onoff(json, "auto_light", &flag))
        {
            if (g_remote.auto_light && !flag)
            {
                g_remote.indoor_light = g_data.led;
            }
            g_remote.auto_light = flag;
        }
        if (json_get_bool_or_onoff(json, "auto_fan", &flag))
        {
            if (g_remote.auto_fan && !flag)
            {
                g_remote.fan_speed = g_data.fan;
            }
            g_remote.auto_fan = flag;
        }

        if (json_get_bool_or_onoff(json, "auto_power", &flag))
        {
            g_remote.auto_power = flag;
        }
        if (json_get_bool_or_onoff(json, "relay", &flag))
        {
            g_remote.relay_on = flag;
            snprintf(g_data.relay, sizeof(g_data.relay), "%s", g_remote.relay_on ? "ON" : "OFF");
        }
        if (json_get_bool_or_onoff(json, "diag", &flag) && flag)
        {
            g_remote.diag_asked = true;
        }
        if (!g_remote.auto_fan && json_get_u8(json, "fan_speed", &num))
        {
            g_remote.fan_speed = num;
        }
        if (!g_remote.auto_light && json_get_u8(json, "indoor_light", &num))
        {
            g_remote.indoor_light = num;
        }
        data_unlock();
    }

    /* Keep live MQTT telemetry streaming for 5 minutes after any valid command */
    s_last_cmd_tick    = xTaskGetTickCount();
    s_telemetry_active = true;
    SEGGER_RTT_printf(0, "[CMD] OK autoL=%d autoF=%d autoP=%d relay=%d fan=%u light=%u diag=%d\r\n",
                      g_remote.auto_light, g_remote.auto_fan, g_remote.auto_power,
                      g_remote.relay_on, g_remote.fan_speed, g_remote.indoor_light,
                      g_remote.diag_asked);
    return true;
}

/* Return true while live 1 Hz MQTT telemetry is active (times out after 5 minutes). */
bool mqtt_telemetry_active(void)
{
    if (!s_telemetry_active)
    {
        return false;
    }

    if ((xTaskGetTickCount() - s_last_cmd_tick) > pdMS_TO_TICKS(TELEMETRY_TIMEOUT_MS))
    {
        s_telemetry_active = false;
        SEGGER_RTT_printf(0, "[MQTT] 5m idle, pausing telemetry\r\n");
        return false;
    }

    return true;
}
