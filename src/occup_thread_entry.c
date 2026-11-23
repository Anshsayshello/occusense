#include "occup_thread.h"
#include "SEGGER_RTT.h"

#define DEBOUNCE_MS  (30U)   /* settle time before reading pins (needed for the door switch later) */

/* One entry per presence input. The interrupt only says "something changed";
 * the thread then reads the real pin levels here. */
typedef struct
{
    bsp_io_port_pin_t pin;
    const char *      name;
    const char *      high_text;   /* meaning of HIGH for this sensor */
    const char *      low_text;    /* meaning of LOW for this sensor  */
    bool              enabled;
    bsp_io_level_t    last;        /* last reported level             */
} occ_input_t;

static occ_input_t g_inputs[] =
{
    /* pin                     name     HIGH        LOW       enabled */
    { BSP_IO_PORT_04_PIN_03, "RADAR", "PRESENT",  "absent", true  },   /* D9, IRQ14 */
    { BSP_IO_PORT_01_PIN_05, "DOOR",  "OPEN",     "CLOSED", false },   /* D2, IRQ0  (later) */
    { BSP_IO_PORT_04_PIN_08, "PIR",   "MOTION",   "idle",   false },   /* D3, IRQ7  (later) */
};
#define NUM_INPUTS (sizeof(g_inputs) / sizeof(g_inputs[0]))

/* Runs in INTERRUPT context: keep it tiny. Just wake occup_thread. */
void presence_irq_callback(external_irq_callback_args_t * p_args)
{
    BaseType_t higher_priority_woken = pdFALSE;
    uint32_t   channel               = p_args->channel;

    xQueueSendFromISR(g_occ_irq_queue, &channel, &higher_priority_woken);
    portYIELD_FROM_ISR(higher_priority_woken);   /* run occup_thread straight away if it is now ready */
}

static uint32_t now_ms(void)
{
    return (uint32_t) ((xTaskGetTickCount() * 1000U) / configTICK_RATE_HZ);
}

static void report(occ_input_t * p_in, bsp_io_level_t level)
{
    uint32_t t = now_ms();
    SEGGER_RTT_printf(0, "[%u.%03u s] %s: %s\r\n", (unsigned) (t / 1000U), (unsigned) (t % 1000U),
                      p_in->name, (BSP_IO_LEVEL_HIGH == level) ? p_in->high_text : p_in->low_text);
}

/* Read every enabled input; report only the ones whose level changed. */
static void scan_inputs(void)
{
    for (uint32_t i = 0; i < NUM_INPUTS; i++)
    {
        bsp_io_level_t level;
        if (!g_inputs[i].enabled || (FSP_SUCCESS != R_IOPORT_PinRead(&g_ioport_ctrl, g_inputs[i].pin, &level)))
        {
            continue;
        }
        if (level != g_inputs[i].last)
        {
            g_inputs[i].last = level;
            report(&g_inputs[i], level);

        }
        if (0U == i)   /* entry 0 = RADAR: mirror it on LED2 (on = PRESENT) */
                             {
                                 R_IOPORT_PinWrite(&g_ioport_ctrl, LED2, level);
                             }
    }
}

static void irq_start(external_irq_instance_t const * p_irq, const char * name)
{
    fsp_err_t err = p_irq->p_api->open(p_irq->p_ctrl, p_irq->p_cfg);
    if (FSP_SUCCESS == err)
    {
        err = p_irq->p_api->enable(p_irq->p_ctrl);
    }
    SEGGER_RTT_printf(0, "%s IRQ %s (err %d)\r\n", name, (FSP_SUCCESS == err) ? "ready" : "FAILED", err);
}

void occup_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    /* Print the starting state of every enabled input */
    for (uint32_t i = 0; i < NUM_INPUTS; i++)
    {
        if (g_inputs[i].enabled && (FSP_SUCCESS == R_IOPORT_PinRead(&g_ioport_ctrl, g_inputs[i].pin, &g_inputs[i].last)))
        {
            report(&g_inputs[i], g_inputs[i].last);
        }
    }

    irq_start(&g_radar_irq, "RADAR");
    /* Later: irq_start(&g_door_irq, "DOOR"); */
    /* Later: irq_start(&g_pir_irq,  "PIR");  */

    while (1)
    {
        uint32_t channel;

        /* Sleep (0 % CPU) until an interrupt says something changed */
        if (pdTRUE == xQueueReceive(g_occ_irq_queue, &channel, portMAX_DELAY))
        {
            vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));                        /* let signals settle      */
            while (pdTRUE == xQueueReceive(g_occ_irq_queue, &channel, 0))  /* drop duplicates         */
            {
            }
            scan_inputs();                                                 /* report real changes only */
        }
    }
}
