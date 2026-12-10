/* wifi_mqtt.h - AT-command driver for the DA16600 Wi-Fi/MQTT module over UART0. */
#ifndef WIFI_MQTT_H
#define WIFI_MQTT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "comms_thread.h"

/* Network, MQTT topic, and command-authentication settings. */
typedef struct
{
    const char *ssid;         /* Wi-Fi network name                                    */
    const char *pass;         /* Wi-Fi password                                        */
    const char *topic;        /* MQTT topic for publishing live telemetry              */
    const char *cmd_topic;    /* MQTT topic subscribed to for incoming JSON commands   */
    const char *diag_topic;   /* MQTT topic for publishing hardware diagnostics        */
    const char *device_pass;  /* shared secret checked inside incoming JSON commands   */
} wifi_cfg_t;

void wifi_init(const wifi_cfg_t *cfg);                  /* save config & reset driver state   */
void wifi_uart_cb(uart_callback_args_t *p_args);        /* UART ISR callback for TX/RX events */
bool wifi_send_at(const char *cmd, const char *expect, uint32_t timeout_ms, char *rx_out, size_t rx_len); /* send AT cmd & wait for reply */
bool wifi_connect(void);                                /* connect to the configured Wi-Fi AP */
bool wifi_is_ok(void);                                  /* query Wi-Fi link status            */

bool mqtt_connect(void);                                /* configure broker/topics & connect  */
bool mqtt_ensure(void);                                 /* reconnect Wi-Fi/MQTT if dropped    */
bool mqtt_pub(const char *msg);                         /* publish raw string to telemetry    */
bool mqtt_pub_data(void);                               /* serialize & publish g_data         */
bool mqtt_pub_diag(void);                               /* serialize & publish g_diag         */
bool mqtt_poll_cmd(void);                               /* process any pending MQTT command   */
bool mqtt_telemetry_active(void);                       /* true for 5 min after last command  */

#endif
