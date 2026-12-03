#include "comms_thread.h"
#include "data.h"
#include "wifi_mqtt.h"
#include "apptime.h"
#include "sheets.h"
#include "SEGGER_RTT.h"
#include <stdio.h>

#define LOOP_SEC    5U
#define COMMS_LOG_TIME  (0)    /* 1 = print the [TIME] line every loop (every 5 s) */
#define IST_SEC     19800
#define SHEETS_URL  "https://script.google.com/macros/s/AKfycbxTRhwJS-j928OlxiQQMr7PYbmbIjNIW0_d8-mT7dKCSgx35FUfpkyIupYEtM4ut_7j/exec"

void da16600_uart_callback(uart_callback_args_t *p_args)
{
    wifi_uart_cb(p_args);
}

void comms_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    fsp_err_t err = R_SCI_UART_Open(&g_uart0_ctrl, &g_uart0_cfg);
    if ((FSP_SUCCESS != err) && (FSP_ERR_ALREADY_OPEN != err))
    {
        SEGGER_RTT_printf(0, "[ERR] UART open failed: %d\r\n", (int)err);
        while (1) { vTaskDelay(pdMS_TO_TICKS(5000)); }
    }

    data_init();
    time_init(IST_SEC);
    sheets_init(SHEETS_URL);

    /* Example direct assignment from any thread */
    g_data.temp   = 26.5f;
    g_data.hum    = 62.0f;
    g_data.light  = 420U;
    g_data.people = 1U;
    g_data.fan    = 70U;
    g_data.led    = 45U;
    snprintf(g_data.state, sizeof(g_data.state), "Occupied");
    snprintf(g_data.rfids, sizeof(g_data.rfids), "A1B2C3D4");
    snprintf(g_data.relay, sizeof(g_data.relay), "ON");

    wifi_cfg_t cfg = {
        .ssid  = "aPhone",
        .pass  = "12345ansh",
        .topic = "occusense/telemetry"
    };
    wifi_init(&cfg);

    vTaskDelay(pdMS_TO_TICKS(2000));

    while (!wifi_connect())
    {
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    (void)time_sync();

    while (1)
    {
        if (!wifi_is_ok())
        {
            while (!wifi_connect())
            {
                vTaskDelay(pdMS_TO_TICKS(4000));
            }
            (void)time_sync();
        }

        time_tick(LOOP_SEC);
        if (COMMS_LOG_TIME)
        {
            time_print();
        }


         if (mqtt_ensure())
          {
              (void)mqtt_pub_data();
              (void)sheets_post();

          }


        vTaskDelay(pdMS_TO_TICKS(LOOP_SEC * 1000U));
    }
}
