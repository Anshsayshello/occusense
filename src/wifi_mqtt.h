#ifndef WIFI_MQTT_H
#define WIFI_MQTT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "comms_thread.h"

typedef struct
{
    const char *ssid;
    const char *pass;
    const char *topic;
    const char *cmd_topic;
    const char *diag_topic;
    const char *device_pass;
} wifi_cfg_t;

void wifi_init(const wifi_cfg_t *cfg);
void wifi_uart_cb(uart_callback_args_t *p_args);
bool wifi_send_at(const char *cmd, const char *expect, uint32_t timeout_ms, char *rx_out, size_t rx_len);
bool wifi_connect(void);
bool wifi_is_ok(void);

bool mqtt_connect(void);
bool mqtt_ensure(void);
bool mqtt_pub(const char *msg);
bool mqtt_pub_data(void);
bool mqtt_pub_diag(void);
bool mqtt_poll_cmd(void);
bool mqtt_telemetry_active(void);

#endif
