/* comms_thread_entry.c - Wi-Fi, MQTT, NTP time, and Google Sheets communication loop.
 *
 * Runs every 250 ms to handle incoming MQTT commands immediately, and every 1 s
 * to tick the clock, gather sensor/energy snapshots, upload pending RFID logs,
 * stream live MQTT telemetry (when active), and post periodic Google Sheets rows.
 */
#include "comms_thread.h"
#include "data.h"
#include "wifi_mqtt.h"
#include "apptime.h"
#include "sheets.h"
#include "occupancy.h"
#include "radar.h"
#include "pir.h"
#include "door.h"
#include "climate.h"
#include "energy.h"
#include "SEGGER_RTT.h"
#include <stdio.h>
#include <string.h>

#define POLL_MS             250U       /* main loop period                                 */
#define TICKS_PER_SEC       4U         /* 4 * 250 ms = 1 second                            */
#define SHEETS_PERIODIC_SEC 25U        /* post a telemetry row to Google Sheets every 60 s */
#define WIFI_CHECK_SEC      15U        /* verify Wi-Fi connection every 15 s               */
#define COMMS_LOG_TIME      (0)        /* set to 1 to print the clock every second         */
#define IST_SEC             19800      /* UTC+05:30 timezone offset in seconds             */
#define SHEETS_URL          "https://script.google.com/macros/s/AKfycbxTRhwJS-j928OlxiQQMr7PYbmbIjNIW0_d8-mT7dKCSgx35FUfpkyIupYEtM4ut_7j/exec"

/* FSP UART0 callback hook -> forwards bytes and TX events to the Wi-Fi driver. */
void da16600_uart_callback(uart_callback_args_t *p_args)
{
    wifi_uart_cb(p_args);
}

/* Pull the latest readings from all sensor/energy modules into shared g_data. */
static void sync_live_data(void)
{
    occ_state_t st = occupancy_get_state();

    if (data_lock(50U))
    {
        snprintf(g_data.state, sizeof(g_data.state), "%s", occupancy_state_name(st));
        g_data.radar = radar_present();
        g_data.pir   = pir_motion();
        g_data.door  = door_open();
        /* Alert if the room is occupied but no one tapped an RFID badge */
        g_data.alert = ((OCC_OCCUPIED == st) && (0U == g_data.people));

        if (climate_valid())
        {
            g_data.temp = (float)climate_temp_c100() / 100.0f;
            g_data.hum  = (float)climate_rh_c100() / 100.0f;
        }

        g_data.light     = energy_light_percent();
        g_data.led       = (uint8_t)energy_light_duty();
        g_data.fan       = (uint8_t)energy_fan_duty();
        g_data.power_mw  = energy_power_mw();
        g_data.used_mwh  = energy_used_mwh();
        g_data.saved_mwh = energy_saved_mwh();
        g_data.saved_pct = energy_saved_percent();
        data_unlock();
    }
}

/* Upload any RFID entry/exit session whose grace window finished and hasn't been posted yet. */
static void sync_pending_rfid_sessions(void)
{
    for (uint8_t i = 0U; i < MAX_RFID_SESSIONS; i++)
    {
        rfid_session_t snap;
        bool pending = false;

        if (data_lock(50U))
        {
            if ((SESS_IDLE != g_sessions[i].state) && !g_sessions[i].sent_ok)
            {
                snap = g_sessions[i];
                pending = true;
            }
            data_unlock();
        }

        if (!pending)
        {
            continue;
        }

        if (sheets_post_rfid(&snap))
        {
            if (data_lock(50U))
            {
                /* Only mark sent if the slot wasn't modified while the HTTP POST was in flight */
                if (g_sessions[i].rev == snap.rev)
                {
                    g_sessions[i].sent_ok = true;
                    /* Free the slot once a completed exit has been logged */
                    if ((SESS_EXITED == g_sessions[i].state) ||
                        (SESS_AUTO_OUT == g_sessions[i].state))
                    {
                        memset(&g_sessions[i], 0, sizeof(g_sessions[i]));
                    }
                }
                data_unlock();
            }
        }
        else
        {
            break; /* network busy/down: retry remaining sessions on the next tick */
        }
    }
}

void comms_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    /* Open UART0 connected to the DA16600 Wi-Fi/BLE module */
    fsp_err_t err = R_SCI_UART_Open(&g_uart0_ctrl, &g_uart0_cfg);
    if ((FSP_SUCCESS != err) && (FSP_ERR_ALREADY_OPEN != err))
    {
        SEGGER_RTT_printf(0, "[ERR] UART open failed: %d\r\n", (int)err);
        while (1) { vTaskDelay(pdMS_TO_TICKS(5000)); }
    }

    data_init();
    time_init(IST_SEC);
    sheets_init(SHEETS_URL);

    wifi_cfg_t cfg = {
        .ssid        = "MeowPhone",
        .pass        = "12345678",
        .topic       = "occusense/telemetry",
        .cmd_topic   = "occusense/cmd",
        .diag_topic  = "occusense/diagnostics",
        .device_pass = "occusense123"
    };
    wifi_init(&cfg);

    vTaskDelay(pdMS_TO_TICKS(2000)); /* wait for DA16600 boot banner to finish */

    while (!wifi_connect())
    {
        vTaskDelay(pdMS_TO_TICKS(4000));
    }

    (void)time_sync();
    (void)mqtt_connect();

    uint32_t sub_ticks  = 0U;
    uint32_t sheets_sec = 0U;
    uint32_t check_sec  = 0U;

    while (1)
    {
        /* 1) Check for any incoming MQTT command every 250 ms for snappy control */
        bool got_cmd   = mqtt_poll_cmd();
        bool send_diag = false;

        if (got_cmd)
        {
            SEGGER_RTT_printf(0, "[COMMS] /cmd received -> publishing telemetry\r\n");
        }

        if (data_lock(50U))
        {
            if (g_remote.diag_asked)
            {
                g_remote.diag_asked = false;
                send_diag = true;
            }
            data_unlock();
        }

        if (send_diag && mqtt_ensure())
        {
            SEGGER_RTT_printf(0, "[COMMS] diag requested -> publishing diagnostics\r\n");
            (void)mqtt_pub_diag();
        }

        /* Reply immediately with fresh telemetry whenever a command arrives */
        if (got_cmd && mqtt_ensure())
        {
            sync_live_data();
            (void)mqtt_pub_data();
        }

        /* 2) Once-per-second tasks */
        if (++sub_ticks >= TICKS_PER_SEC)
        {
            sub_ticks = 0U;

            time_tick(1U);
            if (COMMS_LOG_TIME)
            {
                time_print();
            }

            sync_live_data();
            sync_pending_rfid_sessions();

            sheets_sec++;
            check_sec++;

            if (data_lock(50U))
            {
                g_diag.wifi  = wifi_is_ok();
                g_diag.mqtt  = true;
                g_diag.radar = true;
                g_diag.pir   = true;
                g_diag.door  = true;
                data_unlock();
            }

            /* Stream live MQTT telemetry every 1 s while dashboard session is active */
            if (mqtt_telemetry_active() && mqtt_ensure())
            {
                (void)mqtt_pub_data();
            }

            /* Post a summary row to Google Sheets every 60 s */
            if (sheets_sec >= SHEETS_PERIODIC_SEC)
            {
                sheets_sec = 0U;
                if (wifi_is_ok())
                {
                    (void)sheets_post();
                }
            }

            /* Periodically verify Wi-Fi is still up and reconnect everything if it dropped */
            if (check_sec >= WIFI_CHECK_SEC)
            {
                check_sec = 0U;
                if (!wifi_is_ok())
                {
                    while (!wifi_connect())
                    {
                        vTaskDelay(pdMS_TO_TICKS(4000));
                    }
                    (void)time_sync();
                    (void)mqtt_connect();
                }
            }
        }

        vTaskDelay(pdMS_TO_TICKS(POLL_MS));
    }
}
