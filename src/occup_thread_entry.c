/* occup_thread - the occupancy state machine.
 *
 * Sensors (each in its own module):  radar.c (D9)   pir.c (D3)   door.c (D2)
 * Shared sensor engine:              sensor_input.c (interrupts, debounce, hold time)
 * This file:                         sensor events -> state machine -> room state
 * Other threads read the room state through occupancy.h.
 */
#include "occup_thread.h"
#include "occupancy.h"
#include "sensor_input.h"
#include "radar.h"
#include "pir.h"
#include "door.h"
#include "SEGGER_RTT.h"

#define ENTER_CONFIRM_MS   (5000U)   /* after door/PIR/radar trigger: time allowed to confirm a person */
#define VACATE_DOOR_MS     (15000U)  /* empty-room wait when the door was used (someone likely left)   */
#define VACATE_NODOOR_MS   (60000U)  /* empty-room wait, door unused (radar may miss a still person)   */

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

/* ---------------- Helpers ---------------- */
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

static bool someone_detected(void)
{
    return radar_present() || pir_motion();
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

/* ---------------- The occupancy state machine: one event in, maybe one state change out ---------------- */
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

/* ---------------- Sensor events -> state machine ---------------- */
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

static void report(occ_event_t ev)
{
    log_sensor_event(ev);
    fsm_handle(ev);
}

/* Ask each sensor module whether its (confirmed) level changed; turn changes into events */
static void scan_sensors(void)
{
    if (radar_update()) { report(radar_present() ? EV_RADAR_PRESENT : EV_RADAR_ABSENT); }
    if (door_update())  { report(door_open()     ? EV_DOOR_OPEN     : EV_DOOR_CLOSED);  }
    if (pir_update())   { report(pir_motion()    ? EV_PIR_MOTION    : EV_PIR_IDLE);     }
}

/* ms until the first sensor hold period ends (UINT32_MAX if none pending) */
static uint32_t next_hold_ms(void)
{
    uint32_t wait = radar_hold_left_ms();
    uint32_t pir  = pir_hold_left_ms();
    uint32_t door = door_hold_left_ms();
    if (pir < wait)  { wait = pir;  }
    if (door < wait) { wait = door; }
    return wait;
}

void occup_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    radar_init();
    door_init();
    pir_init();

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

        uint32_t hold_left = next_hold_ms();       /* also wake when a sensor hold period ends */
        if (UINT32_MAX != hold_left)
        {
            TickType_t hold_wait = pdMS_TO_TICKS(hold_left) + 1U;
            if (hold_wait < wait)
            {
                wait = hold_wait;
            }
        }

        /* Sleep until a sensor interrupt, a hold period ending, or the deadline.
         * Check the sensors either way; an expired deadline fires EV_TIMEOUT at the top. */
        (void) sensor_wait_event(wait);
        scan_sensors();
    }
}
