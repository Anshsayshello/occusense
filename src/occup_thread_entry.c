#include "occup_thread.h"
#include "occupancy.h"
#include "SEGGER_RTT.h"

#define DEBOUNCE_MS        (30U)     /* settle time after an interrupt before reading the pins        */
#define ENTER_CONFIRM_MS   (5000U)   /* after door/PIR/radar trigger: time allowed to confirm a person */
#define VACATE_DOOR_MS     (15000U)  /* empty-room wait when the door was used (someone likely left)   */
#define VACATE_NODOOR_MS   (60000U)  /* empty-room wait, door unused (radar may miss a still person)   */
#define RADAR_HOLD_MS      (2000U)   /* radar must stay LOW this long before "absent" is believed      */

/* ---------------- Events and states ---------------- */
typedef enum
{
    EV_NONE = 0,
    EV_RADAR_PRESENT, EV_RADAR_ABSENT,
    EV_DOOR_OPEN,     EV_DOOR_CLOSED,
    EV_PIR_MOTION,    EV_PIR_IDLE,
    EV_TIMEOUT
} occ_event_t;

/* occ_state_t (EMPTY / ENTERING / OCCUPIED / VACATING) is defined in occupancy.h */

static const char * const g_state_names[] = { "EMPTY", "ENTERING", "OCCUPIED", "VACATING" };
static const char * const g_event_names[] = { "-", "radar present", "radar absent", "door opened",
                                              "door closed", "PIR motion", "PIR idle", "timeout" };

/* ---------------- Sensor inputs ---------------- */
typedef struct
{
    bsp_io_port_pin_t pin;
    const char *      name;
    occ_event_t       on_high;     /* event when the pin goes HIGH */
    occ_event_t       on_low;      /* event when the pin goes LOW  */
    bool              enabled;
    uint32_t          hold_low_ms; /* LOW must last this long before on_low is sent (0 = at once) */
    bsp_io_level_t    last;        /* last stable level            */
    bool              low_pending; /* pin went LOW, waiting for hold_low_ms to pass               */
    uint32_t          low_since;   /* when it went LOW (ms)                                       */
} occ_input_t;

enum { IN_RADAR = 0, IN_DOOR = 1, IN_PIR = 2 };   /* must match the row order below */

static occ_input_t g_inputs[] =
{
    /* pin                     name     HIGH event         LOW event         enabled  LOW hold      */
    { BSP_IO_PORT_04_PIN_03, "RADAR", EV_RADAR_PRESENT,  EV_RADAR_ABSENT,  true,    RADAR_HOLD_MS },   /* D9, IRQ14 */
    { BSP_IO_PORT_01_PIN_05, "DOOR",  EV_DOOR_OPEN,      EV_DOOR_CLOSED,   true,    0U            },   /* D2, IRQ0  */
    { BSP_IO_PORT_04_PIN_08, "PIR",   EV_PIR_MOTION,     EV_PIR_IDLE,      true,    0U            },   /* D3, IRQ7  (HC-SR505: power from 5V) */
};
#define NUM_INPUTS (sizeof(g_inputs) / sizeof(g_inputs[0]))

/* ---------------- State machine context ---------------- */
static volatile occ_state_t g_state           = OCC_EMPTY;
static bool                 g_deadline_active = false;
static uint32_t             g_deadline_ms     = 0;
static bool                 g_door_used       = false;   /* door opened/closed since room became OCCUPIED */

/* ---------------- Public interface (see occupancy.h) ---------------- */
occ_state_t occupancy_get_state(void)
{
    return g_state;
}

const char * occupancy_state_name(occ_state_t state)
{
    return ((uint32_t) state < (sizeof(g_state_names) / sizeof(g_state_names[0]))) ? g_state_names[state] : "UNKNOWN";
}

/* Runs in INTERRUPT context: keep it tiny. Just wake occup_thread. */
void presence_irq_callback(external_irq_callback_args_t * p_args)
{
    BaseType_t higher_priority_woken = pdFALSE;
    uint32_t   channel               = p_args->channel;

    xQueueSendFromISR(g_occ_irq_queue, &channel, &higher_priority_woken);
    portYIELD_FROM_ISR(higher_priority_woken);
}

static uint32_t now_ms(void)
{
    /* 64-bit maths: (ticks * 1000) would overflow 32 bits after ~71 minutes */
    return (uint32_t) (((uint64_t) xTaskGetTickCount() * 1000U) / configTICK_RATE_HZ);
}

static void print_time(void)
{
    uint32_t t = now_ms();
    SEGGER_RTT_printf(0, "[%u.%03u s] ", (unsigned) (t / 1000U), (unsigned) (t % 1000U));
}

static bool input_high(uint32_t idx)
{
    return g_inputs[idx].enabled && (BSP_IO_LEVEL_HIGH == g_inputs[idx].last);
}

static bool someone_detected(void)
{
    return input_high(IN_RADAR) || input_high(IN_PIR);
}

static void start_timer(uint32_t ms)
{
    g_deadline_ms     = now_ms() + ms;
    g_deadline_active = true;
}

static void stop_timer(void)
{
    g_deadline_active = false;
}

static void set_state(occ_state_t next, occ_event_t why)
{
    if (next == g_state)
    {
        return;
    }
    print_time();
    SEGGER_RTT_printf(0, "ROOM: %s -> %s (%s)\r\n", g_state_names[g_state], g_state_names[next], g_event_names[why]);

    g_state = next;
    if (OCC_OCCUPIED == next)
    {
        g_door_used = false;   /* start watching for door use afresh */
    }

    /* LED2 on while the room is in use */
    R_IOPORT_PinWrite(&g_ioport_ctrl, LED2,
                      ((OCC_OCCUPIED == next) || (OCC_VACATING == next)) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW);

    if (OCC_EMPTY == next)
    {
        SEGGER_RTT_printf(0, "            room empty -> loads OFF\r\n");
    }
}

/* The occupancy state machine: one event in, maybe one state change out */
static void fsm_handle(occ_event_t ev)
{
    switch (g_state)
    {
        case OCC_EMPTY:
            if ((EV_DOOR_OPEN == ev) || (EV_PIR_MOTION == ev) || (EV_RADAR_PRESENT == ev))
            {
                if (someone_detected())            /* radar/PIR already sees someone: confirmed */
                {
                    set_state(OCC_OCCUPIED, ev);
                }
                else                               /* door opened: wait to see if someone comes in */
                {
                    set_state(OCC_ENTERING, ev);
                    start_timer(ENTER_CONFIRM_MS);
                }
            }
            break;

        case OCC_ENTERING:
            if ((EV_RADAR_PRESENT == ev) || (EV_PIR_MOTION == ev))
            {
                stop_timer();
                set_state(OCC_OCCUPIED, ev);
            }
            else if (EV_TIMEOUT == ev)
            {
                set_state(OCC_EMPTY, ev);          /* door opened but nobody came in */
            }
            break;

        case OCC_OCCUPIED:
            if ((EV_DOOR_OPEN == ev) || (EV_DOOR_CLOSED == ev))
            {
                g_door_used = true;                /* someone may be leaving */
            }
            if (!someone_detected() &&
                ((EV_RADAR_ABSENT == ev) || (EV_PIR_IDLE == ev) || (EV_DOOR_CLOSED == ev)))
            {
                set_state(OCC_VACATING, ev);
                start_timer(g_door_used ? VACATE_DOOR_MS : VACATE_NODOOR_MS);
            }
            break;

        case OCC_VACATING:
            if ((EV_RADAR_PRESENT == ev) || (EV_PIR_MOTION == ev))
            {
                stop_timer();
                set_state(OCC_OCCUPIED, ev);       /* false alarm: someone is still here */
            }
            else if ((EV_DOOR_OPEN == ev) || (EV_DOOR_CLOSED == ev))
            {
                g_door_used = true;                /* door used: likely left, so only shorten the wait */
                uint32_t short_deadline = now_ms() + VACATE_DOOR_MS;
                if ((int32_t) (short_deadline - g_deadline_ms) < 0)
                {
                    g_deadline_ms = short_deadline;
                }
            }
            else if (EV_TIMEOUT == ev)
            {
                set_state(OCC_EMPTY, ev);
            }
            break;

        default:
            break;
    }
}

/* Write v in decimal at p (at least min_digits, zero-padded); returns the next free position */
static char * put_uint(char * p, uint32_t v, uint32_t min_digits)
{
    char     tmp[10];
    uint32_t n = 0;
    do
    {
        tmp[n++] = (char) ('0' + (v % 10U));
        v       /= 10U;
    } while ((0U != v) || (n < min_digits));
    while (n > 0U)
    {
        *p++ = tmp[--n];
    }
    return p;
}

/* One line per sensor event, e.g. "[12.345 s] radar present" (built by hand: snprintf needs too much stack) */
static void log_sensor_event(occ_event_t ev)
{
    char         line[48];
    char *       p    = line;
    uint32_t     t    = now_ms();
    const char * name = g_event_names[ev];

    *p++ = '[';
    p    = put_uint(p, t / 1000U, 1U);
    *p++ = '.';
    p    = put_uint(p, t % 1000U, 3U);
    *p++ = ' '; *p++ = 's'; *p++ = ']'; *p++ = ' ';
    while (('\0' != *name) && (p < &line[sizeof(line) - 3U]))
    {
        *p++ = *name++;
    }
    *p++ = '\r'; *p++ = '\n'; *p = '\0';

    SEGGER_RTT_WriteString(0, line);
}

/* A confirmed level change: remember it and pass the event to the state machine */
static void report_change(uint32_t i, bsp_io_level_t level)
{
    g_inputs[i].last = level;
    occ_event_t ev = (BSP_IO_LEVEL_HIGH == level) ? g_inputs[i].on_high : g_inputs[i].on_low;

    log_sensor_event(ev);          /* e.g. "[12.345 s] radar present" */
    fsm_handle(ev);
}

/* Read every enabled input; turn each real change into an event for the state machine.
 * HIGH is reported at once. LOW is reported only after it has lasted hold_low_ms,
 * so a flickering radar does not make the room look empty. */
static void scan_inputs(void)
{
    for (uint32_t i = 0; i < NUM_INPUTS; i++)
    {
        bsp_io_level_t level;
        if (!g_inputs[i].enabled || (FSP_SUCCESS != R_IOPORT_PinRead(&g_ioport_ctrl, g_inputs[i].pin, &level)))
        {
            continue;
        }

        if (BSP_IO_LEVEL_HIGH == level)
        {
            g_inputs[i].low_pending = false;               /* a flicker: cancel any pending LOW */
            if (BSP_IO_LEVEL_HIGH != g_inputs[i].last)
            {
                report_change(i, level);
            }
        }
        else if (BSP_IO_LEVEL_LOW != g_inputs[i].last)     /* went LOW from HIGH */
        {
            if (0U == g_inputs[i].hold_low_ms)
            {
                report_change(i, level);
            }
            else if (!g_inputs[i].low_pending)             /* start the hold period */
            {
                g_inputs[i].low_pending = true;
                g_inputs[i].low_since   = now_ms();
            }
            else if ((now_ms() - g_inputs[i].low_since) >= g_inputs[i].hold_low_ms)
            {
                g_inputs[i].low_pending = false;           /* stayed LOW long enough */
                report_change(i, level);
            }
        }
    }
}

/* Milliseconds until the first pending LOW hold ends (UINT32_MAX if none pending) */
static uint32_t hold_wait_ms(void)
{
    uint32_t wait = UINT32_MAX;
    for (uint32_t i = 0; i < NUM_INPUTS; i++)
    {
        if (g_inputs[i].low_pending)
        {
            uint32_t held = now_ms() - g_inputs[i].low_since;
            uint32_t left = (held >= g_inputs[i].hold_low_ms) ? 0U : (g_inputs[i].hold_low_ms - held);
            if (left < wait)
            {
                wait = left;
            }
        }
    }
    return wait;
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

    /* Read the starting level of every enabled input */
    for (uint32_t i = 0; i < NUM_INPUTS; i++)
    {
        if (g_inputs[i].enabled)
        {
            R_IOPORT_PinRead(&g_ioport_ctrl, g_inputs[i].pin, &g_inputs[i].last);
            SEGGER_RTT_printf(0, "%s starts %s\r\n", g_inputs[i].name,
                              (BSP_IO_LEVEL_HIGH == g_inputs[i].last) ? "HIGH" : "LOW");
        }
    }

    irq_start(&g_radar_irq, "RADAR");
    irq_start(&g_door_irq,  "DOOR");
    irq_start(&g_pir_irq,   "PIR");

    /* Starting room state */
    R_IOPORT_PinWrite(&g_ioport_ctrl, LED2, BSP_IO_LEVEL_LOW);
    if (someone_detected())
    {
        set_state(OCC_OCCUPIED, EV_RADAR_PRESENT);
    }
    else
    {
        SEGGER_RTT_printf(0, "ROOM: EMPTY\r\n");
    }

    while (1)
    {
        TickType_t wait = portMAX_DELAY;

        if (g_deadline_active)
        {
            int32_t left = (int32_t) (g_deadline_ms - now_ms());
            if (left <= 0)                         /* deadline reached: deliver a timeout event */
            {
                stop_timer();
                fsm_handle(EV_TIMEOUT);
                continue;
            }
            wait = pdMS_TO_TICKS((uint32_t) left); /* sleep only until the next deadline */
        }

        uint32_t hold_left = hold_wait_ms();       /* also wake when a radar hold period ends */
        if (UINT32_MAX != hold_left)
        {
            TickType_t hold_wait = pdMS_TO_TICKS(hold_left) + 1U;
            if (hold_wait < wait)
            {
                wait = hold_wait;
            }
        }

        uint32_t channel;
        if (pdTRUE == xQueueReceive(g_occ_irq_queue, &channel, wait))
        {
            vTaskDelay(pdMS_TO_TICKS(DEBOUNCE_MS));                        /* let signals settle   */
            while (pdTRUE == xQueueReceive(g_occ_irq_queue, &channel, 0))  /* drop duplicates      */
            {
            }
        }
        /* Woken by an interrupt or by a hold period ending: check the pins either way.
         * If the VACATING/ENTERING deadline ran out, the check at the top fires EV_TIMEOUT. */
        scan_inputs();
    }
}
