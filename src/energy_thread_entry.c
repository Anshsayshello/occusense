/* energy_thread - light sensing, load control and energy estimate.
 *
 *   A0 (AN000)       : LDR light sensor (optional, see LIGHT_SENSOR_FITTED)
 *   D10 (P301, GPT4 B): "light" LED - brightness follows room state + daylight
 *   D5  (P409, GPT1 A): "fan"   LED - speed follows room state + temperature
 *
 * Inputs : occupancy_get_state() (occup_thread), climate_temp_c100() (control_thread)
 * Outputs: two PWM duties, and the readings/estimates in energy.h
 */
#include "energy_thread.h"
#include "energy.h"
#include "occupancy.h"
#include "climate.h"
#include "radar.h"
#include "pir.h"
#include "door.h"
#include "SEGGER_RTT.h"

/* ---------------- Settings ---------------- */
#define LIGHT_SENSOR_FITTED (0)        /* set to 1 once the LDR + 10k are wired to A0        */

#define LOOP_MS             (100U)     /* control loop period                                */
#define STATUS_EVERY_MS     (10000U)   /* RTT status line period (also printed on state change) */
#define RAMP_STEP_PCT       (5U)       /* max duty change per loop: 0 -> 100 % fades in 2 s  */

/* LDR calibration (A0 voltage): replace with your own readings */
#define ADC_MAX_COUNTS      (4095U)
#define ADC_VREF_MV         (3300U)
#define LDR_DARK_MV         (100U)     /* LDR covered                                        */
#define LDR_BRIGHT_MV       (3000U)    /* phone torch on the LDR                             */

/* Fan: speed rises with temperature between these two points (hundredths of a degree) */
#define FAN_T_LOW_C100      (2500)     /* at or below 25.00 C: minimum speed                 */
#define FAN_T_HIGH_C100     (3000)     /* at or above 30.00 C: full speed                    */
#define FAN_MIN_DUTY        (25U)      /* "low" speed while the room is occupied             */
#define FAN_NO_TEMP_DUTY    (50U)      /* used if the HS4001 has no reading yet              */

#define VACATING_LIGHT_PCT  (30U)      /* light dims to 30 % of normal: "about to switch off" */

/* Energy model: the LEDs stand in for real room loads with these ratings.
 * Power is taken as rated power x duty (a simplification; a real fan's power
 * falls faster than linearly with speed). */
#define LIGHT_RATED_MW      (10000U)   /* 10 W LED tube                                      */
#define FAN_RATED_MW        (60000U)   /* 60 W ceiling fan                                   */

/* ---------------- Shared results (written only by this thread) ---------------- */
static volatile uint32_t g_light_pct   = 0;
static volatile uint32_t g_light_duty  = 0;
static volatile uint32_t g_fan_duty    = 0;
static volatile uint32_t g_power_mw    = 0;
static volatile uint32_t g_used_mwh    = 0;
static volatile uint32_t g_saved_mwh   = 0;
static volatile uint32_t g_saved_pct   = 0;

bool     energy_light_fitted(void)  { return (0 != LIGHT_SENSOR_FITTED); }
uint32_t energy_light_percent(void) { return g_light_pct;  }
uint32_t energy_light_duty(void)    { return g_light_duty; }
uint32_t energy_fan_duty(void)      { return g_fan_duty;   }
uint32_t energy_power_mw(void)      { return g_power_mw;   }
uint32_t energy_used_mwh(void)      { return g_used_mwh;   }
uint32_t energy_saved_mwh(void)     { return g_saved_mwh;  }
uint32_t energy_saved_percent(void) { return g_saved_pct;  }

/* ---------------- PWM helpers ---------------- */
static uint32_t g_light_period = 0;    /* timer counts per PWM period (read from the driver) */
static uint32_t g_fan_period   = 0;

static uint32_t pwm_start(timer_instance_t const * p_timer, const char * name)
{
    timer_info_t info = { 0 };
    fsp_err_t    err  = p_timer->p_api->open(p_timer->p_ctrl, p_timer->p_cfg);
    if (FSP_SUCCESS == err)
    {
        err = p_timer->p_api->infoGet(p_timer->p_ctrl, &info);
    }
    if (FSP_SUCCESS == err)
    {
        err = p_timer->p_api->start(p_timer->p_ctrl);
    }
    SEGGER_RTT_printf(0, "%s PWM %s (err %d)\r\n", name, (FSP_SUCCESS == err) ? "ready" : "FAILED", err);
    if (TIMER_MODE_PWM != p_timer->p_cfg->mode)
    {
        SEGGER_RTT_printf(0, "%s PWM WARNING: timer Mode is not PWM in FSP - LED will not dim/light\r\n", name);
    }
    return (FSP_SUCCESS == err) ? info.period_counts : 0U;
}

/* pin: which of the timer's two outputs drives the LED (GTIOCA or GTIOCB) */
static void pwm_set(timer_instance_t const * p_timer, uint32_t period, gpt_io_pin_t pin, uint32_t pct)
{
    if (0U == period)
    {
        return;                         /* timer failed to start */
    }
    uint32_t  counts = (uint32_t) (((uint64_t) period * pct) / 100U);
    fsp_err_t err    = p_timer->p_api->dutyCycleSet(p_timer->p_ctrl, counts, pin);

    /* Report a failure once per timer (this runs every 100 ms, so don't flood RTT).
     * Typical cause: the timer's Mode in FSP is not "PWM" -> FSP_ERR_INVALID_MODE. */
    static timer_instance_t const * p_warned[2] = { NULL, NULL };
    if ((FSP_SUCCESS != err) && (p_warned[0] != p_timer) && (p_warned[1] != p_timer))
    {
        p_warned[(NULL == p_warned[0]) ? 0 : 1] = p_timer;
        SEGGER_RTT_printf(0, "PWM duty set FAILED on channel %u (err %d) - check timer Mode = PWM in FSP\r\n",
                          (unsigned) p_timer->p_cfg->channel, err);
    }
}

#define LIGHT_PWM_PIN   GPT_IO_PIN_GTIOCB   /* D10 = P301 = GTIOC4B */
#define FAN_PWM_PIN     GPT_IO_PIN_GTIOCA   /* D5  = P409 = GTIOC1A */

/* Move 'now' towards 'target' by at most RAMP_STEP_PCT: smooth fades instead of jumps */
static uint32_t ramp(uint32_t now, uint32_t target)
{
    if (target > now) { return ((target - now) > RAMP_STEP_PCT) ? (now + RAMP_STEP_PCT) : target; }
    if (target < now) { return ((now - target) > RAMP_STEP_PCT) ? (now - RAMP_STEP_PCT) : target; }
    return now;
}

/* ---------------- Sensing ---------------- */
#if LIGHT_SENSOR_FITTED
static bool g_adc_ok = false;

static uint32_t ldr_read_mv(void)
{
    uint16_t     counts = 0;
    adc_status_t status = { .state = ADC_STATE_SCAN_IN_PROGRESS };

    g_adc0.p_api->scanStart(g_adc0.p_ctrl);
    while (ADC_STATE_IDLE != status.state)          /* a conversion takes a few microseconds */
    {
        g_adc0.p_api->scanStatusGet(g_adc0.p_ctrl, &status);
    }
    g_adc0.p_api->read(g_adc0.p_ctrl, ADC_CHANNEL_0, &counts);
    return ((uint32_t) counts * ADC_VREF_MV) / ADC_MAX_COUNTS;
}

/* Map the calibrated dark..bright voltage range to 0..100 % */
static uint32_t light_percent(uint32_t mv)
{
    if (mv >= LDR_BRIGHT_MV) { return 100U; }
    if (mv <= LDR_DARK_MV)   { return 0U;   }
    return ((mv - LDR_DARK_MV) * 100U) / (LDR_BRIGHT_MV - LDR_DARK_MV);
}
#endif

/* ---------------- Control rules ---------------- */
/* Light: on while someone is (or may be) in the room; dimmer when there is daylight */
static uint32_t light_target(occ_state_t state, uint32_t ambient_pct)
{
    uint32_t normal = energy_light_fitted() ? (100U - ambient_pct) : 100U;   /* daylight harvesting */

    switch (state)
    {
        case OCC_ENTERING:
        case OCC_OCCUPIED: return normal;
        case OCC_VACATING: return (normal * VACATING_LIGHT_PCT) / 100U;      /* warning dim */
        default:           return 0U;                                        /* EMPTY: off  */
    }
}

/* Fan: on only once occupancy is confirmed; faster when warmer */
static uint32_t fan_target(occ_state_t state)
{
    if ((OCC_OCCUPIED != state) && (OCC_VACATING != state))
    {
        return 0U;
    }
    if (!climate_valid())
    {
        return FAN_NO_TEMP_DUTY;
    }
    int32_t t = climate_temp_c100();
    if (t <= FAN_T_LOW_C100)  { return FAN_MIN_DUTY; }
    if (t >= FAN_T_HIGH_C100) { return 100U; }
    return FAN_MIN_DUTY + (uint32_t) (((t - FAN_T_LOW_C100) * (int32_t) (100U - FAN_MIN_DUTY)) /
                                      (FAN_T_HIGH_C100 - FAN_T_LOW_C100));
}

void energy_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    g_light_period = pwm_start(&g_pwm_light, "LIGHT");
    g_fan_period   = pwm_start(&g_pwm_fan,   "FAN");
    pwm_set(&g_pwm_light, g_light_period, LIGHT_PWM_PIN, 0U);
    pwm_set(&g_pwm_fan,   g_fan_period,   FAN_PWM_PIN,   0U);

#if LIGHT_SENSOR_FITTED
    fsp_err_t err = g_adc0.p_api->open(g_adc0.p_ctrl, g_adc0.p_cfg);
    if (FSP_SUCCESS == err)
    {
        err = g_adc0.p_api->scanCfg(g_adc0.p_ctrl, g_adc0.p_channel_cfg);
    }
    g_adc_ok = (FSP_SUCCESS == err);
    SEGGER_RTT_printf(0, "ADC %s (err %d)\r\n", g_adc_ok ? "ready" : "FAILED", err);
    uint32_t light_mv = g_adc_ok ? ldr_read_mv() : 0U;
#else
    SEGGER_RTT_printf(0, "LDR not fitted: light LED runs at full brightness when occupied\r\n");
#endif

    uint64_t used_mw_ms     = 0;        /* energy in milliwatt-milliseconds (no rounding loss) */
    uint64_t baseline_mw_ms = 0;        /* same, for a room with both loads always at 100 %    */
    uint32_t last_state     = UINT32_MAX;   /* forces one report on the first loop */
    uint32_t status_ms      = 0;            /* time since the last status line     */
    uint32_t last_sensors   = UINT32_MAX;   /* radar/PIR/door bits at the last status line */

    while (1)
    {
        vTaskDelay(pdMS_TO_TICKS(LOOP_MS));

        /* 1. Sense */
#if LIGHT_SENSOR_FITTED
        if (g_adc_ok)
        {
            light_mv    = ((light_mv * 7U) + ldr_read_mv()) / 8U;   /* smooth out flicker/noise */
            g_light_pct = light_percent(light_mv);
        }
#endif
        occ_state_t state = occupancy_get_state();

        /* 2. Decide, then ramp towards the targets */
        uint32_t light_goal = light_target(state, g_light_pct);
        uint32_t fan_goal   = fan_target(state);
        g_light_duty = ramp(g_light_duty, light_goal);
        g_fan_duty   = ramp(g_fan_duty,   fan_goal);

        /* 3. Act */
        pwm_set(&g_pwm_light, g_light_period, LIGHT_PWM_PIN, g_light_duty);
        pwm_set(&g_pwm_fan,   g_fan_period,   FAN_PWM_PIN,   g_fan_duty);

        /* 4. Estimate energy: power = rated x duty, energy += power x loop time */
        g_power_mw      = ((LIGHT_RATED_MW * g_light_duty) + (FAN_RATED_MW * g_fan_duty)) / 100U;
        used_mw_ms     += (uint64_t) g_power_mw * LOOP_MS;
        baseline_mw_ms += (uint64_t) (LIGHT_RATED_MW + FAN_RATED_MW) * LOOP_MS;
        g_used_mwh      = (uint32_t) (used_mw_ms / 3600000U);
        g_saved_mwh     = (uint32_t) ((baseline_mw_ms - used_mw_ms) / 3600000U);
        g_saved_pct     = (uint32_t) (((baseline_mw_ms - used_mw_ms) * 100U) / baseline_mw_ms);

        /* 5. Status line: at once when the room state or any sensor changes, otherwise every STATUS_EVERY_MS.
         *    Shows the TARGET levels (the LEDs may still be fading towards them).
         *    Energy figures are not printed here; they are available through energy.h / MQTT. */
        uint32_t sensors = (radar_present() ? 1U : 0U) | (pir_motion() ? 2U : 0U) | (door_open() ? 4U : 0U);
        status_ms += LOOP_MS;
        if (((uint32_t) state != last_state) || (sensors != last_sensors) || (status_ms >= STATUS_EVERY_MS))
        {
            last_state   = (uint32_t) state;
            last_sensors = sensors;
            status_ms    = 0U;

            /* Sensor levels: shows which sensor is holding the room OCCUPIED */
            SEGGER_RTT_printf(0, "[STATUS] %s | radar %s PIR %s door %s | light %u %% fan %u %% | ",
                              occupancy_state_name(state),
                              radar_present() ? "ON " : "off",
                              pir_motion()    ? "ON " : "off",
                              door_open()     ? "open" : "shut",
                              (unsigned) light_goal, (unsigned) fan_goal);
#if LIGHT_SENSOR_FITTED
            SEGGER_RTT_printf(0, "ambient %u %% | ", (unsigned) g_light_pct);
#endif
            if (climate_valid())
            {
                int32_t t  = climate_temp_c100();
                int32_t rh = climate_rh_c100();
                SEGGER_RTT_printf(0, "T %d.%02d C RH %d %%\r\n", (int) (t / 100), (int) (t % 100), (int) (rh / 100));
            }
            else
            {
                SEGGER_RTT_printf(0, "T -- (no HS4001 reading)\r\n");
            }
        }
    }
}
