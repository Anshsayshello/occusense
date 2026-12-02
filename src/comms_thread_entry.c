#include "comms_thread.h"
#include "SEGGER_RTT.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#define WIFI_SSID           "MeowPhone"
#define WIFI_PASS           "12345678"

#define MQTT_TOPIC          "occusense/telemetry"

#define COMMS_VERBOSE       (0)    /* 1 = print every AT command, reply and publish (for debugging) */
#define WIFI_ENABLED        (0)    /* 0 = skip Wi-Fi/MQTT entirely (sensor testing without the module) */

static volatile bool     g_tx_done        = false;
static volatile bool     g_wifi_connected = false;
static volatile bool     g_mqtt_connected = false;

static char              g_rx_buf[512];
static volatile uint16_t g_rx_idx         = 0;
static char              g_cmd_buf[512];

static void log_status(const char *tag)
{
    SEGGER_RTT_printf(0, "[%s] wifi_connected: %s | mqtt_connected: %s\r\n",
                      tag,
                      g_wifi_connected ? "true" : "false",
                      g_mqtt_connected ? "true" : "false");
}

void da16600_uart_callback(uart_callback_args_t *p_args)
{
    if (NULL == p_args)
    {
        return;
    }

    if (UART_EVENT_TX_COMPLETE == p_args->event)
    {
        g_tx_done = true;
    }
    else if (UART_EVENT_RX_CHAR == p_args->event)
    {
        if (g_rx_idx < (sizeof(g_rx_buf) - 1U))
        {
            g_rx_buf[g_rx_idx++] = (char)p_args->data;
            g_rx_buf[g_rx_idx]   = '\0';
        }
    }
}

static bool uart_send_expect(const char *cmd, const char *expect, uint32_t timeout_ms)
{
    memset(g_rx_buf, 0, sizeof(g_rx_buf));
    g_rx_idx  = 0;
    g_tx_done = false;

    if (COMMS_VERBOSE)
    {
        SEGGER_RTT_printf(0, "[TX] %s", cmd);
    }

    fsp_err_t err = R_SCI_UART_Write(&g_uart0_ctrl, (const uint8_t *)cmd, (uint32_t)strlen(cmd));
    if (FSP_SUCCESS != err)
    {
        SEGGER_RTT_printf(0, "[ERR] UART Write failed: %d\r\n", (int)err);
        return false;
    }

    uint32_t tx_wait = 0;
    while (!g_tx_done && (tx_wait < 500U))
    {
        vTaskDelay(pdMS_TO_TICKS(1));
        tx_wait++;
    }

    if (!g_tx_done)
    {
        SEGGER_RTT_printf(0, "[ERR] TX timeout\r\n");
        return false;
    }

    uint32_t elapsed = 0;
    while (elapsed < timeout_ms)
    {
        if (NULL != strstr(g_rx_buf, expect))
        {
            if (COMMS_VERBOSE)
            {
                SEGGER_RTT_printf(0, "[RX] %s\r\n", g_rx_buf);
            }
            return true;
        }

        if (NULL != strstr(g_rx_buf, "ERROR"))
        {
            SEGGER_RTT_printf(0, "[ERR_RESP expect='%s'] RX='%s'\r\n", expect, g_rx_buf);
            return false;
        }

        vTaskDelay(pdMS_TO_TICKS(20));
        elapsed += 20U;
    }

    SEGGER_RTT_printf(0, "[TIMEOUT expect='%s'] RX='%s'\r\n",
                      expect,
                      (g_rx_idx > 0U) ? g_rx_buf : "<empty>");
    return false;
}

static bool wifi_plain_uart_connect(void)
{
    g_wifi_connected = false;
    g_mqtt_connected = false;
    log_status("WIFI_INIT");

    if (!uart_send_expect("AT\r\n", "OK", 1000U))
    {
        log_status("NO_AT_RESP");
        return false;
    }

    uart_send_expect("ATE0\r\n", "OK", 1000U);

    if (uart_send_expect("AT+WFSTA\r\n", "+WFSTA:1", 2000U))
    {
        g_wifi_connected = true;
        log_status("WIFI_ALREADY_OK");
        return true;
    }

    uart_send_expect("AT+WFMODE=0\r\n", "OK", 2000U);
    snprintf(g_cmd_buf, sizeof(g_cmd_buf), "AT+WFJAPA=%s,%s\r\n", WIFI_SSID, WIFI_PASS);

    if (uart_send_expect(g_cmd_buf, "+WFJAP:1", 15000U))
    {
        g_wifi_connected = true;
        log_status("WIFI_OK");
        return true;
    }

    g_wifi_connected = false;
    log_status("WIFI_FAIL");
    return false;
}

static bool mqtt_plain_uart_connect(void)
{
    g_mqtt_connected = false;
    log_status("MQTT_INIT");

    snprintf(g_cmd_buf, sizeof(g_cmd_buf), "AT+NWMQTP=%s\r\n", MQTT_TOPIC);
    uart_send_expect(g_cmd_buf, "OK", 3000U);

    if (uart_send_expect("AT+NWMQCL=1\r\n", "OK", 8000U))
    {
        g_mqtt_connected = true;
        log_status("MQTT_OK");
        return true;
    }

    log_status("MQTT_CONN_ERR");
    return false;
}

static bool mqtt_plain_uart_publish(const char *payload)
{
    /* 1. Single-quoted message with topic */
    snprintf(g_cmd_buf, sizeof(g_cmd_buf), "AT+NWMQMSG='%s',%s\r\n", payload, MQTT_TOPIC);
    if (uart_send_expect(g_cmd_buf, "OK", 5000U))
    {
        if (COMMS_VERBOSE)
        {
            log_status("PUB_OK");
        }
        return true;
    }

    /* 2. Single-quoted message only (using topic set by AT+NWMQTP) */
    snprintf(g_cmd_buf, sizeof(g_cmd_buf), "AT+NWMQMSG='%s'\r\n", payload);
    if (uart_send_expect(g_cmd_buf, "OK", 5000U))
    {
        if (COMMS_VERBOSE)
        {
            log_status("PUB_OK");
        }
        return true;
    }

    /* 3. Unquoted message only */
    snprintf(g_cmd_buf, sizeof(g_cmd_buf), "AT+NWMQMSG=%s\r\n", payload);
    if (uart_send_expect(g_cmd_buf, "OK", 5000U))
    {
        if (COMMS_VERBOSE)
        {
            log_status("PUB_OK");
        }
        return true;
    }

    log_status("PUB_ERR");
    return false;
}

void comms_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    if (!WIFI_ENABLED)
    {
        SEGGER_RTT_printf(0, "Wi-Fi disabled (WIFI_ENABLED = 0)\r\n");
        while (1)
        {
            vTaskDelay(portMAX_DELAY);     /* sleep forever: uses no CPU */
        }
    }

    fsp_err_t err = R_SCI_UART_Open(&g_uart0_ctrl, &g_uart0_cfg);
    if ((FSP_SUCCESS != err) && (FSP_ERR_ALREADY_OPEN != err))
    {
        SEGGER_RTT_printf(0, "[ERR] UART Open failed: %d\r\n", (int)err);
        while (1)
        {
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
    }

    vTaskDelay(pdMS_TO_TICKS(2000));

    while (!wifi_plain_uart_connect())
    {
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    mqtt_plain_uart_connect();

    const char *short_msg = "occusense_test_1";
    const char *sample_json =
        "{\"occupancy\":{\"state\":\"Occupied\",\"total_people\":1,\"rfids\":[\"A1B2C3D4\"]},"
        "\"environment\":{\"temperature\":26.5,\"humidity\":62,\"ambient_light\":420},"
        "\"actuators\":{\"fan_pwm\":70,\"led_pwm\":45,\"relay_state\":\"ON\"}}";

    bool sent_short_once = false;

    while (1)
    {
        g_wifi_connected = uart_send_expect("AT+WFSTA\r\n", "+WFSTA:1", 2000U);

        if (!g_wifi_connected)
        {
            g_mqtt_connected = false;
            log_status("WIFI_LOST");
            while (!wifi_plain_uart_connect())
            {
                vTaskDelay(pdMS_TO_TICKS(4000));
            }
            mqtt_plain_uart_connect();
        }

        if (!g_mqtt_connected)
        {
            mqtt_plain_uart_connect();
        }

        if (g_mqtt_connected)
        {
            if (!sent_short_once)
            {
                sent_short_once = mqtt_plain_uart_publish(short_msg);
            }
            else
            {
                mqtt_plain_uart_publish(sample_json);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}
