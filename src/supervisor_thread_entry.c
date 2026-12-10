/* supervisor_thread_entry.c - simple heartbeat thread that blinks LED1 every 500 ms. */
#include "supervisor_thread.h"
#include "SEGGER_RTT.h"

void supervisor_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    SEGGER_RTT_printf(0, "OccuSense boot OK\r\n");

    bsp_io_level_t led_level = BSP_IO_LEVEL_LOW;

    while (1)
    {
        /* Toggle LED1 between LOW and HIGH on each pass */
        led_level = (led_level == BSP_IO_LEVEL_LOW) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;

        fsp_err_t err = R_IOPORT_PinWrite(&g_ioport_ctrl, LED1, led_level);
        if (FSP_SUCCESS != err)
        {
            SEGGER_RTT_printf(0, "LED write failed: %d\r\n", err);
        }

        /* LED1 blinking = firmware alive (no RTT print: it flooded the log) */
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}
