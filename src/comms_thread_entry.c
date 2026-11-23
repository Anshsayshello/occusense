#include "comms_thread.h"
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#define WIFI_SSID       "MeowPhone"
#define WIFI_PASS       "12345678"
#define MQTT_BROKER     "broker.hivemq.com"
#define MQTT_PORT       "1883"
#define MQTT_TOPIC      "occusense/telemetry"

static volatile bool g_tx_done = false;
static char          g_rx_buf[256];
static volatile uint16_t g_rx_idx = 0;

/* UART Interrupt Callback */
void wifi_uart_callback(uart_callback_args_t *p_args) {
    if (p_args->event == UART_EVENT_TX_COMPLETE) {
        g_tx_done = true;
    } else if (p_args->event == UART_EVENT_RX_CHAR) {
        if (g_rx_idx < (sizeof(g_rx_buf) - 1)) {
            g_rx_buf[g_rx_idx++] = (char)p_args->data;
            g_rx_buf[g_rx_idx]   = '\0';
        }
    }
}

/* Send an AT command and wait for an expected substring (e.g., "OK") */
static bool da16600_send_cmd(const char *cmd, const char *expect, uint32_t timeout_ms) {
    memset(g_rx_buf, 0, sizeof(g_rx_buf));
    g_rx_idx  = 0;
    g_tx_done = false;

    R_SCI_UART_Write(&g_uart0_ctrl, (uint8_t *)cmd, strlen(cmd));
    while (!g_tx_done) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }

    uint32_t elapsed = 0;
    while (elapsed < timeout_ms) {
        if (strstr(g_rx_buf, expect) != NULL) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
        elapsed += 20;
    }
    return false;
}

static bool da16600_wifi_mqtt_init(void) {
    char cmd[128];

    /* 1. Check module alive */
    if (!da16600_send_cmd("AT\r\n", "OK", 1000)) {
        return false;
    }

    /* 2. Set Station mode & connect to Wi-Fi */
    da16600_send_cmd("AT+WFMODE=0\r\n", "OK", 2000);
    snprintf(cmd, sizeof(cmd), "AT+WFJAPA=%s,%s\r\n", WIFI_SSID, WIFI_PASS);
    if (!da16600_send_cmd(cmd, "+WFJAP:1", 15000)) {
        return false;
    }

    /* 3. Configure & start MQTT client */
    snprintf(cmd, sizeof(cmd), "AT+NWMQBR=%s,%s\r\n", MQTT_BROKER, MQTT_PORT);
    da16600_send_cmd(cmd, "OK", 2000);

    snprintf(cmd, sizeof(cmd), "AT+NWMQTP=%s\r\n", MQTT_TOPIC);
    da16600_send_cmd(cmd, "OK", 2000);

    if (!da16600_send_cmd("AT+NWMQCL=1\r\n", "+NWMQCL:1", 10000)) {
        return false;
    }

    return true;
}

void comms_thread_entry(void *pvParameters) {
    FSP_PARAMETER_NOT_USED(pvParameters);

    R_SCI_UART_Open(&g_uart0_ctrl, &g_uart0_cfg);
    vTaskDelay(pdMS_TO_TICKS(2000)); /* Let DA16600 finish booting */

    while (!da16600_wifi_mqtt_init()) {
        vTaskDelay(pdMS_TO_TICKS(3000)); /* Retry until connected */
    }

    /* Sample JSON matching your HTML dashboard */
    const char *sample_json =
        "{\"occupancy\":{\"state\":\"Occupied\",\"total_people\":1,"
        "\"rfids\":[\"A1B2C3D4\"],\"unauthorized_rfids\":[],\"alert\":false},"
        "\"environment\":{\"temperature\":26.5,\"humidity\":62,\"ambient_light\":420},"
        "\"actuators\":{\"fan_pwm\":70,\"led_pwm\":45,\"relay_state\":\"ON\"},"
        "\"energy\":{\"power\":34.2,\"savings\":0.125}}";

    char pub_cmd[512];

    while (1) {
        /* DA16600 wraps payload in single quotes so JSON quotes/commas pass cleanly */
        snprintf(pub_cmd, sizeof(pub_cmd), "AT+NWMQMSG='%s',%s\r\n", sample_json, MQTT_TOPIC);
        da16600_send_cmd(pub_cmd, "OK", 3000);

        vTaskDelay(pdMS_TO_TICKS(5000)); /* Publish every 5 seconds */
    }
}
