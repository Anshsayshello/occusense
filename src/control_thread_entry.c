#include "control_thread.h"
#include "SEGGER_RTT.h"
#include "climate.h"

/* Latest good reading, shared through climate.h (written only by this thread) */
static volatile bool    g_climate_valid = false;
static volatile int32_t g_temp_c100     = 0;
static volatile int32_t g_rh_c100       = 0;

bool    climate_valid(void)     { return g_climate_valid; }
int32_t climate_temp_c100(void) { return g_temp_c100; }
int32_t climate_rh_c100(void)   { return g_rh_c100; }

/* Open the I2C bus (SCI0) and create the RTOS objects the bus driver needs.
 * Based on Renesas's "Quick Setup" for rm_comms_i2c. */
static fsp_err_t i2c_bus_open(void)
{
    i2c_master_instance_t * p_i2c = (i2c_master_instance_t *) g_comms_i2c_bus0_extended_cfg.p_driver_instance;

    fsp_err_t err = p_i2c->p_api->open(p_i2c->p_ctrl, p_i2c->p_cfg);
    if (FSP_SUCCESS != err)
    {
        return err;
    }

    /* Semaphore: lets the thread sleep while an I2C transfer is in progress */
    if (NULL != g_comms_i2c_bus0_extended_cfg.p_blocking_semaphore)
    {
        *(g_comms_i2c_bus0_extended_cfg.p_blocking_semaphore->p_semaphore_handle) =
            xSemaphoreCreateCountingStatic(1, 0, g_comms_i2c_bus0_extended_cfg.p_blocking_semaphore->p_semaphore_memory);
    }

    /* Mutex: stops two threads using the bus at the same time */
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

    /* 1. Bus first, then the sensor, then start 1 Hz periodic measurement */
    fsp_err_t err = i2c_bus_open();
    if (FSP_SUCCESS == err)
    {
        err = g_hs400x_sensor0.p_api->open(g_hs400x_sensor0.p_ctrl, g_hs400x_sensor0.p_cfg);
    }
    if (FSP_SUCCESS == err)
    {
        err = g_hs400x_sensor0.p_api->measurementStart(g_hs400x_sensor0.p_ctrl);
    }
    if (FSP_SUCCESS != err)
    {
        SEGGER_RTT_printf(0, "HS4001 init failed: %d\r\n", err);
        while (1)
        {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    SEGGER_RTT_printf(0, "HS4001 ready\r\n");

    rm_hs400x_raw_data_t raw;    /* bytes straight from the sensor */
    rm_hs400x_data_t     data;   /* converted to degrees C and %RH */
    uint32_t             readings = 0;

    while (1)
    {
        /* 2. Wait for the sensor's next result (it measures every 1 s) */
        vTaskDelay(pdMS_TO_TICKS(1000));

        /* 3. Read the raw bytes over I2C */
        err = g_hs400x_sensor0.p_api->read(g_hs400x_sensor0.p_ctrl, &raw);
        if (FSP_SUCCESS != err)
        {
            SEGGER_RTT_printf(0, "HS4001 read error: %d\r\n", err);
            continue;
        }

        /* 4. Convert to real units; the driver also checks the checksum */
        err = g_hs400x_sensor0.p_api->dataCalculate(g_hs400x_sensor0.p_ctrl, &raw, &data);
        if (FSP_ERR_SENSOR_INVALID_DATA == err)
        {
            continue;    /* stale or corrupted sample: skip it, try again next second */
        }
        if (FSP_SUCCESS != err)
        {
            SEGGER_RTT_printf(0, "HS4001 calc error: %d\r\n", err);
            continue;
        }

        /* 5. Publish for other threads (energy_thread uses the temperature for the fan) */
        g_temp_c100     = (data.temperature.integer_part * 100) + data.temperature.decimal_part;
        g_rh_c100       = (data.humidity.integer_part * 100) + data.humidity.decimal_part;
        g_climate_valid = true;

        /* 6. Print the first reading, then once every 30 s, e.g. "T = 26.43 C   RH = 58.10 %" */
        if (0U == (readings++ % 30U))
        {
            SEGGER_RTT_printf(0, "T = %d.%02d C   RH = %d.%02d %%\r\n",
                              data.temperature.integer_part, data.temperature.decimal_part,
                              data.humidity.integer_part,    data.humidity.decimal_part);
        }
    }
}
