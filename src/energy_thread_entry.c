#include "energy_thread.h"
#include "energy.h"
#include "occupancy.h"
#include "climate.h"
#include "data.h"
#include "radar.h"
#include "pir.h"
#include "door.h"
#include "SEGGER_RTT.h"
#include <stdio.h>
#include <string.h>

#define LIGHT_SENSOR_FITTED  (1)
#define RELAY_LED_PIN        BSP_IO_PORT_01_PIN_11

#define LOOP_MS              (100U)
#define STATUS_EVERY_MS      (10000U)   /* RTT status line period (also printed on any change) */
#define RAMP_STEP            (5U)

#define LIGHT_RATED_MW       (10000U)
#define FAN_RATED_MW         (60000U)

#define TEMP_OFF_C100        (2400)
#define TEMP_MAX_C100        (3400)
#define FAN_MIN_DUTY         (25U)
#define FAN_FALLBACK_DUTY    (50U)

#define LDR_DARK_MV          (250U)
#define LDR_BRIGHT_MV        (2900U)
#define LIGHT_MIN_DUTY       (10U)
#define LIGHT_FALLBACK_DUTY  (80U)

static volatile uint32_t g_light_pct  = 0U;
static volatile uint32_t g_light_duty = 0U;
static volatile uint32_t g_fan_duty   = 0U;
static volatile uint32_t g_power_mw   = 0U;
static volatile uint32_t g_used_mwh   = 0U;
static volatile uint32_t g_saved_mwh  = 0U;
static volatile uint32_t g_saved_pct  = 0U;

bool     energy_light_fitted(void)  { return (LIGHT_SENSOR_FITTED != 0); }
uint32_t energy_light_percent(void) { return g_light_pct; }
uint32_t energy_light_duty(void)    { return g_light_duty; }
uint32_t energy_fan_duty(void)      { return g_fan_duty; }
uint32_t energy_power_mw(void)      { return g_power_mw; }
uint32_t energy_used_mwh(void)      { return g_used_mwh; }
uint32_t energy_saved_mwh(void)     { return g_saved_mwh; }
uint32_t energy_saved_percent(void) { return g_saved_pct; }

static uint32_t ramp_toward(uint32_t cur, uint32_t target)
{
    if (cur < target)
    {
        return ((cur + RAMP_STEP) > target) ? target : (cur + RAMP_STEP);
    }
    if (cur > target)
    {
        return (cur > (target + RAMP_STEP)) ? (cur - RAMP_STEP) : target;
    }
    return cur;
}

static void pwm_set(const timer_instance_t *p_timer, uint32_t pin, uint32_t pct)
{
    if (pct > 100U)
    {
        pct = 100U;
    }

    timer_info_t info;
    if (FSP_SUCCESS != p_timer->p_api->infoGet(p_timer->p_ctrl, &info))
    {
        return;
    }

    uint32_t counts = (uint32_t)(((uint64_t)info.period_counts * pct) / 100ULL);
    (void)p_timer->p_api->dutyCycleSet(p_timer->p_ctrl, counts, pin);
}

#if LIGHT_SENSOR_FITTED
static uint32_t ldr_read_mv(void)
{
    uint16_t raw = 0U;
    (void)R_ADC_ScanStart(&g_adc0_ctrl);
    vTaskDelay(pdMS_TO_TICKS(2));
    if (FSP_SUCCESS != R_ADC_Read(&g_adc0_ctrl, ADC_CHANNEL_0, &raw))
    {
        return 0U;
    }
    return ((uint32_t)raw * 3300U) / 4095U;
}

static uint32_t ldr_to_light_pct(uint32_t mv)
{
    if (mv <= LDR_DARK_MV)   { return 0U; }
    if (mv >= LDR_BRIGHT_MV) { return 100U; }
    return ((mv - LDR_DARK_MV) * 100U) / (LDR_BRIGHT_MV - LDR_DARK_MV);
}
#endif

static uint32_t light_target(occ_state_t occ, uint32_t ambient_pct)
{
    /* Light comes on as soon as someone may be entering, so they never wait in the dark */
    if ((OCC_ENTERING != occ) && (OCC_OCCUPIED != occ) && (OCC_VACATING != occ))
    {
        return 0U;
    }

#if LIGHT_SENSOR_FITTED
    uint32_t needed = (ambient_pct >= 100U) ? 0U : (100U - ambient_pct);
    if ((needed > 0U) && (needed < LIGHT_MIN_DUTY))
    {
        needed = LIGHT_MIN_DUTY;
    }
    return needed;
#else
    (void)ambient_pct;
    return LIGHT_FALLBACK_DUTY;
#endif
}

static uint32_t fan_target(occ_state_t occ)
{
    if ((OCC_OCCUPIED != occ) && (OCC_VACATING != occ))
    {
        return 0U;
    }

    if (!climate_valid())
    {
        return FAN_FALLBACK_DUTY;
    }

    int32_t t  = climate_temp_c100();
    int32_t rh = climate_rh_c100();
    uint32_t speed = 0U;

    if (t >= TEMP_MAX_C100)
    {
        speed = 100U;
    }
    else if (t > TEMP_OFF_C100)
    {
        uint32_t span = (uint32_t)(TEMP_MAX_C100 - TEMP_OFF_C100);
        uint32_t pos  = (uint32_t)(t - TEMP_OFF_C100);
        speed = FAN_MIN_DUTY + ((pos * (100U - FAN_MIN_DUTY)) / span);
    }

    if (rh > 6500)
    {
        uint32_t boost = (uint32_t)((rh - 6500) / 150);
        if (boost > 20U) { boost = 20U; }
        speed += boost;
        if ((speed > 0U) && (speed < FAN_MIN_DUTY)) { speed = FAN_MIN_DUTY; }
        if (speed > 100U) { speed = 100U; }
    }

    return speed;
}

void energy_thread_entry(void *pvParameters)
{
    FSP_PARAMETER_NOT_USED(pvParameters);

    fsp_err_t l_err = g_pwm_light.p_api->open(g_pwm_light.p_ctrl, g_pwm_light.p_cfg);
    (void)g_pwm_light.p_api->start(g_pwm_light.p_ctrl);
    pwm_set(&g_pwm_light, GPT_IO_PIN_GTIOCB, 0U);

    fsp_err_t f_err = g_pwm_fan.p_api->open(g_pwm_fan.p_ctrl, g_pwm_fan.p_cfg);
    (void)g_pwm_fan.p_api->start(g_pwm_fan.p_ctrl);
    pwm_set(&g_pwm_fan, GPT_IO_PIN_GTIOCA, 0U);

    (void)R_IOPORT_PinWrite(&g_ioport_ctrl, RELAY_LED_PIN, BSP_IO_LEVEL_LOW);

#if LIGHT_SENSOR_FITTED
    (void)R_ADC_Open(&g_adc0_ctrl, &g_adc0_cfg);
    (void)R_ADC_ScanCfg(&g_adc0_ctrl, &g_adc0_channel_cfg);
#endif

    if (data_lock(50U))
    {
        g_diag.pwm_light = (FSP_SUCCESS == l_err) || (FSP_ERR_ALREADY_OPEN == l_err);
        g_diag.pwm_fan   = (FSP_SUCCESS == f_err) || (FSP_ERR_ALREADY_OPEN == f_err);
        g_diag.ldr       = (LIGHT_SENSOR_FITTED != 0);
        data_unlock();
    }

    uint64_t used_mw_ms  = 0ULL;
    uint64_t base_mw_ms  = 0ULL;
    occ_state_t prev_occ = OCC_EMPTY;
    uint32_t last_state   = UINT32_MAX;   /* forces one status line on the first loop */
    uint32_t last_sensors = UINT32_MAX;   /* radar/PIR/door bits at the last status line */
    uint32_t status_ms    = 0U;           /* time since the last status line */

    while (1)
    {
        occ_state_t occ = occupancy_get_state();

#if LIGHT_SENSOR_FITTED
        g_light_pct = ldr_to_light_pct(ldr_read_mv());
#else
        g_light_pct = 0U;
#endif

        remote_ctrl_t rc;
        if (data_lock(50U))
        {
            if (g_remote.auto_power && (OCC_EMPTY == occ) && (OCC_EMPTY != prev_occ))
            {
                g_remote.relay_on   = false;
                g_remote.auto_light = true;
                g_remote.auto_fan   = true;
                snprintf(g_data.relay, sizeof(g_data.relay), "OFF");
            }
            rc = g_remote;
            data_unlock();
        }
        else
        {
            rc.auto_light   = true;
            rc.auto_fan     = true;
            rc.auto_power   = true;
            rc.relay_on     = false;
            rc.fan_speed    = 0U;
            rc.indoor_light = 0U;
            rc.diag_asked   = false;
        }

        prev_occ = occ;

        (void)R_IOPORT_PinWrite(&g_ioport_ctrl,
                                RELAY_LED_PIN,
                                rc.relay_on ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW);

        uint32_t lt = rc.auto_light ? light_target(occ, g_light_pct) : (uint32_t)rc.indoor_light;
        uint32_t ft = rc.auto_fan   ? fan_target(occ)                : (uint32_t)rc.fan_speed;

        g_light_duty = ramp_toward(g_light_duty, lt);
        g_fan_duty   = ramp_toward(g_fan_duty, ft);

        pwm_set(&g_pwm_light, GPT_IO_PIN_GTIOCB, g_light_duty);
        pwm_set(&g_pwm_fan,   GPT_IO_PIN_GTIOCA, g_fan_duty);

        g_power_mw = ((LIGHT_RATED_MW * g_light_duty) + (FAN_RATED_MW * g_fan_duty)) / 100U;
        used_mw_ms += (uint64_t)g_power_mw * LOOP_MS;
        base_mw_ms += (uint64_t)(LIGHT_RATED_MW + FAN_RATED_MW) * LOOP_MS;

        g_used_mwh  = (uint32_t)(used_mw_ms / 3600000ULL);
        uint64_t saved_mw_ms = (base_mw_ms > used_mw_ms) ? (base_mw_ms - used_mw_ms) : 0ULL;
        g_saved_mwh = (uint32_t)(saved_mw_ms / 3600000ULL);
        g_saved_pct = (base_mw_ms > 0ULL) ? (uint32_t)((saved_mw_ms * 100ULL) / base_mw_ms) : 0U;

        /* Status line: at once when the room state or any sensor changes, otherwise every STATUS_EVERY_MS.
         * Shows the TARGET levels (the LEDs may still be fading towards them). */
        uint32_t sensors = (radar_present() ? 1U : 0U) | (pir_motion() ? 2U : 0U) | (door_open() ? 4U : 0U);
        status_ms += LOOP_MS;
        if (((uint32_t)occ != last_state) || (sensors != last_sensors) || (status_ms >= STATUS_EVERY_MS))
        {
            last_state   = (uint32_t)occ;
            last_sensors = sensors;
            status_ms    = 0U;

            SEGGER_RTT_printf(0, "[STATUS] %s | radar %s PIR %s door %s | light %u %% fan %u %% | ",
                              occupancy_state_name(occ),
                              radar_present() ? "ON " : "off",
                              pir_motion()    ? "ON " : "off",
                              door_open()     ? "open" : "shut",
                              (unsigned)lt, (unsigned)ft);
#if LIGHT_SENSOR_FITTED
            SEGGER_RTT_printf(0, "ambient %u %% | ", (unsigned)g_light_pct);
#endif
            if (climate_valid())
            {
                int32_t t  = climate_temp_c100();
                int32_t rh = climate_rh_c100();
                SEGGER_RTT_printf(0, "T %d.%02d C RH %d %%\r\n", (int)(t / 100), (int)(t % 100), (int)(rh / 100));
            }
            else
            {
                SEGGER_RTT_printf(0, "T -- (no HS4001 reading)\r\n");
            }
        }

        vTaskDelay(pdMS_TO_TICKS(LOOP_MS));
    }
}
