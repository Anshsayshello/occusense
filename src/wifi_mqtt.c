#include "wifi_mqtt.h"
#include "data.h"
#include "SEGGER_RTT.h"
#include <stdio.h>
#include <string.h>

#define RX_BUF_LEN   512U
#define CMD_BUF_LEN  512U

#define MQTT_BROKER  "broker.hivemq.com"   /* public test broker */
#define MQTT_PORT    "1883"

#define WIFI_VERBOSE (0)    /* 1 = print every AT command [TX] and reply [RX]; errors always print */

static wifi_cfg_t s_cfg = {
    .ssid  = "MeowPhone",
    .pass  = "12345678",
    .topic = "occusense/telemetry"
};

static volatile bool     s_tx_done = false;
static volatile bool     s_wifi_ok = false;
static volatile bool     s_mqtt_ok = false;
static char              s_rx[RX_BUF_LEN];
static volatile uint16_t s_rx_idx  = 0U;
static char              s_cmd[CMD_BUF_LEN];

static void log_state(const char *tag)
{
    SEGGER_RTT_printf(0, "[%s] wifi=%s mqtt=%s\r\n",
                      tag,
                      s_wifi_ok ? "1" : "0",
                      s_mqtt_ok ? "1" : "0");
}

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

void wifi_init(const wifi_cfg_t *cfg)
{
    if (NULL != cfg)
    {
        if (NULL != cfg->ssid)  { s_cfg.ssid  = cfg->ssid;  }
        if (NULL != cfg->pass)  { s_cfg.pass  = cfg->pass;  }
        if (NULL != cfg->topic) { s_cfg.topic = cfg->topic; }
    }

    s_tx_done = false;
    s_wifi_ok = false;
    s_mqtt_ok = false;
    s_rx_idx  = 0U;
    s_rx[0]   = '\0';
}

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
        if (s_rx_idx < (sizeof(s_rx) - 1U))
        {
            s_rx[s_rx_idx++] = (char)p_args->data;
            s_rx[s_rx_idx]   = '\0';
        }
    }
}

bool wifi_send_at(const char *cmd, const char *expect, uint32_t ms, char *rx, size_t rx_len)
{
    bool ok = send_expect(cmd, expect, ms);
    if ((NULL != rx) && (rx_len > 0U))
    {
        snprintf(rx, rx_len, "%s", s_rx);
    }
    return ok;
}

bool wifi_is_ok(void)
{
    s_wifi_ok = send_expect("AT+WFSTA\r\n", "+WFSTA:1", 2000U);
    if (!s_wifi_ok)
    {
        s_mqtt_ok = false;
    }
    return s_wifi_ok;
}

bool wifi_connect(void)
{
    s_wifi_ok = false;
    s_mqtt_ok = false;
    log_state("WIFI_INIT");

    if (!send_expect("AT\r\n", "OK", 1000U))
    {
        return false;
    }

    (void)send_expect("ATE0\r\n", "OK", 1000U);

    if (send_expect("AT+WFSTA\r\n", "+WFSTA:1", 2000U))
    {
        s_wifi_ok = true;
        log_state("WIFI_OK");
        return true;
    }

    (void)send_expect("AT+WFMODE=0\r\n", "OK", 2000U);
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

bool mqtt_connect(void)
{
    s_mqtt_ok = false;

    /* Stop the client first: the broker/topic can only be changed while it is off */
    (void)send_expect("AT+NWMQCL=0\r\n", "OK", 3000U);

    /* Always set the broker. The module remembers it in flash, but a module that was
     * never configured (e.g. a new kit) has none and can never connect. */
    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQBR=%s,%s\r\n", MQTT_BROKER, MQTT_PORT);
    (void)send_expect(s_cmd, "OK", 3000U);

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQTP=%s\r\n", s_cfg.topic);
    (void)send_expect(s_cmd, "OK", 3000U);

    /* "OK" only means the command was accepted. The module reports the real
     * broker connection asynchronously: +NWMQCL:1 = connected, +NWMQCL:0 = not. */
    if (send_expect("AT+NWMQCL=1\r\n", "+NWMQCL:1", 10000U))
    {
        s_mqtt_ok = true;
        log_state("MQTT_OK");
        return true;
    }

    log_state("MQTT_FAIL");
    return false;
}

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

bool mqtt_pub(const char *msg)
{
    if ((NULL == msg) || !s_mqtt_ok)
    {
        return false;
    }

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQMSG='%s',%s\r\n", msg, s_cfg.topic);
    if (send_expect(s_cmd, "OK", 5000U))
    {
        return true;
    }

    snprintf(s_cmd, sizeof(s_cmd), "AT+NWMQMSG='%s'\r\n", msg);
    return send_expect(s_cmd, "OK", 5000U);
}

bool mqtt_pub_data(void)
{
    char json[384] = { 0 };
    if (!data_to_json(json, sizeof(json)))
    {
        return false;
    }
    return mqtt_pub(json);
}
