/* control_thread_entry.c - owns the RC522 RFID reader and HS4001 temperature/humidity sensor.
 *
 * Polls the RFID reader every 50 ms (with non-blocking LED blink feedback) and
 * reads the I2C HS4001 climate sensor + ticks RFID session timers every 1 second.
 */
#include "control_thread.h"
#include "climate.h"
#include "rfid.h"
#include "data.h"
#include "hal_data.h"
#include "SEGGER_RTT.h"

#define CTRL_LOOP_MS         (50U)     /* main loop period (20 Hz)                        */
#define CLIMATE_PERIOD_TICKS (20U)     /* 20 * 50 ms = 1 second for climate & RFID ticks  */

/* Latest HS4001 readings shared through climate.h getters */
static volatile bool    g_climate_valid = false;
static volatile int32_t g_temp_c100     = 0;
static volatile int32_t g_rh_c100       = 0;

bool    climate_valid(void)     { return g_climate_valid; }
int32_t climate_temp_c100(void) { return g_temp_c100; }
int32_t climate_rh_c100(void)   { return g_rh_c100; }

static rc522_uid_t g_uid;

/* Non-blocking LED blinker state for RFID tap confirmation */
typedef struct
{
    bool       active;
    bool       led_on;
    uint8_t    remaining_toggles;
    TickType_t step_ticks;
    TickType_t next_tick;
} led_alert_t;

static led_alert_t s_led_alert = { 0 };

/* Start blinking RFID_LED_PIN 'blinks' times without blocking the control loop. */
static void led_alert_start(uint8_t blinks, uint32_t half_period_ms)
{
    s_led_alert.active            = true;
    s_led_alert.led_on            = true;
    s_led_alert.remaining_toggles = (uint8_t)((blinks * 2U) - 1U);
    s_led_alert.step_ticks        = pdMS_TO_TICKS(half_period_ms);
    if (0U == s_led_alert.step_ticks)
    {
        s_led_alert.step_ticks = 1U;
    }
    s_led_alert.next_tick = xTaskGetTickCount() + s_led_alert.step_ticks;
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, RFID_LED_PIN, BSP_IO_LEVEL_HIGH);
}

/* Advance the non-blocking RFID LED blinker when its next toggle time is reached. */
static void led_alert_service(void)
{
    if (!s_led_alert.active)
    {
        return;
    }

    TickType_t now = xTaskGetTickCount();
    if ((int32_t)(now - s_led_alert.next_tick) >= 0)
    {
        if (0U == s_led_alert.remaining_toggles)
        {
            s_led_alert.led_on = false;
            s_led_alert.active = false;
            (void) R_IOPORT_PinWrite(&g_ioport_ctrl, RFID_LED_PIN, BSP_IO_LEVEL_LOW);
            return;
        }

        s_led_alert.led_on = !s_led_alert.led_on;
        s_led_alert.remaining_toggles--;
        s_led_alert.next_tick = now + s_led_alert.step_ticks;
        (void) R_IOPORT_PinWrite(&g_ioport_ctrl,
                                 RFID_LED_PIN,
                                 s_led_alert.led_on ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW);
    }
}

/* Open the FSP I2C master driver and create the RTOS sync primitives used by rm_comms_i2c. */
static fsp_err_t i2c_bus_open(void)
{
    i2c_master_instance_t *p_i2c = (i2c_master_instance_t *)g_comms_i2c_bus0_extended_cfg.p_driver_instance;

    fsp_err_t err = p_i2c->p_api->open(p_i2c->p_ctrl, p_i2c->p_cfg);
    if (FSP_SUCCESS != err)
    {
        return err;
    }

    if (NULL != g_comms_i2c_bus0_extended_cfg.p_blocking_semaphore)
    {
        *(g_comms_i2c_bus0_extended_cfg.p_blocking_semaphore->p_semaphore_handle) =
            xSemaphoreCreateCountingStatic(1, 0, g_comms_i2c_bus0_extended_cfg.p_blocking_semaphore->p_semaphore_memory);
    }

    if (NULL != g_comms_i2c_bus0_extended_cfg.p_bus_recursive_mutex)
    {
        *(g_comms_i2c_bus0_extended_cfg.p_bus_recursive_mutex->p_mutex_handle) =
            xSemaphoreCreateRecursiveMutexStatic(g_comms_i2c_bus0_extended_cfg.p_bus_recursive_mutex->p_mutex_memory);
    }

    return FSP_SUCCESS;
}

void control_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    rc522_pcd_init();
    rfid_occupancy_init();
    (void) R_IOPORT_PinWrite(&g_ioport_ctrl, RFID_LED_PIN, BSP_IO_LEVEL_LOW);

    /* Initialize the HS4001 sensor on I2C; keep RFID running even if it isn't connected */
    bool hs4001_ok = false;
    fsp_err_t err = i2c_bus_open();
    if (FSP_SUCCESS == err)
    {
        err = g_hs400x_sensor0.p_api->open(g_hs400x_sensor0.p_ctrl, g_hs400x_sensor0.p_cfg);
    }
    if (FSP_SUCCESS == err)
    {
        err = g_hs400x_sensor0.p_api->measurementStart(g_hs400x_sensor0.p_ctrl);
    }
    if (FSP_SUCCESS == err)
    {
        hs4001_ok = true;
        SEGGER_RTT_printf(0, "HS4001 ready\r\n");
    }
    else
    {
        SEGGER_RTT_printf(0, "HS4001 init failed: %d (continuing with RFID)\r\n", err);
    }

    rm_hs400x_raw_data_t raw;
    rm_hs400x_data_t     data;
    uint32_t   readings     = 0U;
    uint32_t   sub_ticks    = 0U;
    uint32_t   poll_ticks   = 0U;
    TickType_t ignore_until = 0U;   /* short 500 ms re-read guard after a successful card read */

    while (1)
    {
        led_alert_service();

        /* Read RC522 version register as a quick health check & poll for a card */
        uint8_t    ver    = rc522_read_reg(REG_VERSION);
        uint8_t    irq    = 0U;
        uint8_t    rc_err = 0U;
        TickType_t now    = xTaskGetTickCount();

        if (((int32_t)(now - ignore_until) >= 0) &&
            rc522_picc_is_new_card_present(&irq, &rc_err))
        {
            if (rc522_picc_read_card_serial(&g_uid, &irq, &rc_err))
            {
                char uid_str[21] = { 0 };
                rc522_format_uid_compact(&g_uid, uid_str, (uint32_t) sizeof(uid_str));
                SEGGER_RTT_printf(0, "ver=0x%02X UID:%s\r\n", ver, uid_str);

                /* 1 long blink on entry, 2 short blinks on exit */
                rfid_event_t ev = rfid_process_uid(&g_uid);
                if (RFID_EVENT_ENTERED == ev)
                {
                    led_alert_start(1U, 500U);
                }
                else if (RFID_EVENT_EXITED == ev)
                {
                    led_alert_start(2U, 200U);
                }

                ignore_until = xTaskGetTickCount() + pdMS_TO_TICKS(500U);
            }
            else
            {
                SEGGER_RTT_printf(0, "ver=0x%02X Card present, serial err=0x%02X irq=0x%02X\r\n",
                                  ver, rc_err, irq);
            }
        }

        /* Print RFID heartbeat every 2 seconds (40 * 50 ms) */
        if (++poll_ticks >= 40U)
        {
            poll_ticks = 0U;
            SEGGER_RTT_printf(0, "[RFID] ver=0x%02X irq=0x%02X err=0x%02X\r\n", ver, irq, rc_err);
        }

        /* Once-per-second tasks: tick RFID sessions, sample HS4001, update diagnostics */
        sub_ticks++;
        if (sub_ticks >= CLIMATE_PERIOD_TICKS)
        {
            sub_ticks = 0U;
            rfid_session_tick();

            if (hs4001_ok)
            {
                err = g_hs400x_sensor0.p_api->read(g_hs400x_sensor0.p_ctrl, &raw);
                if (FSP_SUCCESS == err)
                {
                    err = g_hs400x_sensor0.p_api->dataCalculate(g_hs400x_sensor0.p_ctrl, &raw, &data);
                    if (FSP_SUCCESS == err)
                    {
                        g_temp_c100     = (data.temperature.integer_part * 100) + data.temperature.decimal_part;
                        g_rh_c100       = (data.humidity.integer_part * 100) + data.humidity.decimal_part;
                        g_climate_valid = true;

                        if (0U == (readings++ % 30U))
                        {
                            SEGGER_RTT_printf(0, "T = %d.%02d C RH = %d.%02d %%\r\n",
                                              data.temperature.integer_part, data.temperature.decimal_part,
                                              data.humidity.integer_part, data.humidity.decimal_part);
                        }
                    }
                }
            }

            if (data_lock(50U))
            {
                /* Known valid MFRC522 silicon version IDs: 0x92 (v2.0), 0x88 (v1.0), 0xB2 (clone) */
                g_diag.rfid    = (0xB2U == ver) || (0x92U == ver) || (0x88U == ver);
                g_diag.climate = hs4001_ok && g_climate_valid;
                data_unlock();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(CTRL_LOOP_MS));
    }
}
