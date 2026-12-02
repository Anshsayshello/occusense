/* sensor_input.c - shared engine for the digital presence sensors. See sensor_input.h. */
#include "sensor_input.h"
#include "SEGGER_RTT.h"

#define DEBOUNCE_MS  (30U)    /* settle time after an interrupt before reading the pins */

static uint32_t now_ms(void)
{
    /* 64-bit maths: (ticks * 1000) would overflow 32 bits after ~71 minutes */
    return (uint32_t) (((uint64_t) xTaskGetTickCount() * 1000U) / configTICK_RATE_HZ);
}

/* Runs in INTERRUPT context for all three sensor IRQs (set as the callback in FSP).
 * Keep it tiny: just wake occup_thread through the queue. */
void presence_irq_callback(external_irq_callback_args_t * p_args)
{
    BaseType_t higher_priority_woken = pdFALSE;
    uint32_t   channel               = p_args->channel;

    xQueueSendFromISR(g_occ_irq_queue, &channel, &higher_priority_woken);
    portYIELD_FROM_ISR(higher_priority_woken);
}

bool sensor_wait_event(TickType_t timeout)
{
    uint32_t channel;
    if (pdTRUE != xQueueReceive(g_occ_irq_queue, &channel, timeout))
    {
        return false;
    }
    vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));                        /* let signals settle */
    while (pdTRUE == xQueueReceive(g_occ_irq_queue, &channel, 0))  /* drop duplicates    */
    {
    }
    return true;
}

void sensor_input_start(sensor_input_t * p_in)
{
    p_in->low_pending = false;
    if (!p_in->enabled)
    {
        SEGGER_RTT_printf(0, "%s disabled\r\n", p_in->name);
        return;
    }

    R_IOPORT_PinRead(&g_ioport_ctrl, p_in->pin, &p_in->level);
    SEGGER_RTT_printf(0, "%s starts %s\r\n", p_in->name, (BSP_IO_LEVEL_HIGH == p_in->level) ? "HIGH" : "LOW");

    fsp_err_t err = p_in->p_irq->p_api->open(p_in->p_irq->p_ctrl, p_in->p_irq->p_cfg);
    if (FSP_SUCCESS == err)
    {
        err = p_in->p_irq->p_api->enable(p_in->p_irq->p_ctrl);
    }
    SEGGER_RTT_printf(0, "%s IRQ %s (err %d)\r\n", p_in->name, (FSP_SUCCESS == err) ? "ready" : "FAILED", err);
}

bool sensor_input_update(sensor_input_t * p_in)
{
    bsp_io_level_t level;
    if (!p_in->enabled || (FSP_SUCCESS != R_IOPORT_PinRead(&g_ioport_ctrl, p_in->pin, &level)))
    {
        return false;
    }

    if (BSP_IO_LEVEL_HIGH == level)
    {
        p_in->low_pending = false;                 /* a flicker: cancel any pending LOW */
        if (BSP_IO_LEVEL_HIGH != p_in->level)
        {
            p_in->level = BSP_IO_LEVEL_HIGH;
            return true;
        }
        return false;
    }

    if (BSP_IO_LEVEL_LOW == p_in->level)           /* already LOW: nothing new */
    {
        return false;
    }
    if (0U == p_in->hold_low_ms)                   /* no hold time: report at once */
    {
        p_in->level = BSP_IO_LEVEL_LOW;
        return true;
    }
    if (!p_in->low_pending)                        /* start the hold period */
    {
        p_in->low_pending = true;
        p_in->low_since   = now_ms();
        return false;
    }
    if ((now_ms() - p_in->low_since) >= p_in->hold_low_ms)
    {
        p_in->low_pending = false;                 /* stayed LOW long enough */
        p_in->level       = BSP_IO_LEVEL_LOW;
        return true;
    }
    return false;
}

bool sensor_input_high(sensor_input_t const * p_in)
{
    return p_in->enabled && (BSP_IO_LEVEL_HIGH == p_in->level);
}

uint32_t sensor_input_hold_left(sensor_input_t const * p_in)
{
    if (!p_in->low_pending)
    {
        return UINT32_MAX;
    }
    uint32_t held = now_ms() - p_in->low_since;
    return (held >= p_in->hold_low_ms) ? 0U : (p_in->hold_low_ms - held);
}
