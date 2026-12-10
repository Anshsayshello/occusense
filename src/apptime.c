/* apptime.c - software real-time clock backed by DA16600 NTP time sync.
 * After syncing once over Wi-Fi, comms_thread calls time_tick(1) every second
 * so timestamps stay up to date without polling the Wi-Fi module continuously.
 */
#include "apptime.h"
#include "wifi_mqtt.h"
#include "data.h"
#include "SEGGER_RTT.h"
#include <stdio.h>
#include <string.h>

/* Current date/time components and sync status */
static int32_t  s_tz_sec   = 0;       /* timezone offset from UTC in seconds */
static uint16_t s_year     = 2026U;
static uint8_t  s_month    = 11U;
static uint8_t  s_day      = 28U;
static uint8_t  s_hour     = 0U;
static uint8_t  s_min      = 0U;
static uint8_t  s_sec      = 0U;
static bool     s_synced   = false;   /* true once NTP returns a valid date/time */
static bool     s_reboot_set = false; /* ensures g_data.last_reboot is recorded once */

/* Return the number of days in month 'm' (1..12) of year 'y', handling leap years. */
static uint8_t month_days(uint16_t y, uint8_t m)
{
    static const uint8_t d[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    bool leap = ((0U == (y % 4U)) && (0U != (y % 100U))) || (0U == (y % 400U));
    if ((2U == m) && leap)
    {
        return 29U;
    }
    return ((m >= 1U) && (m <= 12U)) ? d[m - 1U] : 30U;
}

/* Format current time as ISO-8601 and copy it into the shared g_data struct. */
static void update_data_time(void)
{
    char iso[24] = { 0 };
    snprintf(iso, sizeof(iso), "%04u-%02u-%02uT%02u:%02u:%02uZ",
             s_year, s_month, s_day, s_hour, s_min, s_sec);

    if (data_lock(50U))
    {
        snprintf(g_data.time, sizeof(g_data.time), "%s", iso);
        /* Capture the first valid synced timestamp as the device's boot time */
        if (s_synced && !s_reboot_set)
        {
            snprintf(g_data.last_reboot, sizeof(g_data.last_reboot), "%s", iso);
            s_reboot_set = true;
        }
        data_unlock();
    }
}

/* Extract YYYY-MM-DD HH:MM:SS from an AT+TIME response string. */
static bool parse_time(const char *str)
{
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0;
    /* Find the first '-' separating year and month, then step back 4 chars for the year */
    const char *p = strstr(str, "-");
    if ((NULL == p) || ((p - str) < 4))
    {
        return false;
    }

    if (6 == sscanf(p - 4, "%d-%d-%d%*c%d:%d:%d", &y, &mo, &d, &h, &mi, &s))
    {
        /* Basic sanity check to reject uninitialized (e.g. 1970) or garbled dates */
        if ((y >= 2020) && (mo >= 1) && (mo <= 12) && (d >= 1) && (d <= 31) &&
            (h >= 0) && (h <= 23) && (mi >= 0) && (mi <= 59) && (s >= 0) && (s <= 59))
        {
            s_year   = (uint16_t)y;
            s_month  = (uint8_t)mo;
            s_day    = (uint8_t)d;
            s_hour   = (uint8_t)h;
            s_min    = (uint8_t)mi;
            s_sec    = (uint8_t)s;
            s_synced = true;
            return true;
        }
    }
    return false;
}

/* Store timezone offset and publish the initial placeholder time to g_data. */
void time_init(int32_t tz_sec)
{
    s_tz_sec     = tz_sec;
    s_synced     = false;
    s_reboot_set = false;
    update_data_time();
}

/* Configure timezone + SNTP on the Wi-Fi module and query the current time. */
bool time_sync(void)
{
    char cmd[96] = { 0 };
    char rx[256] = { 0 };

    snprintf(cmd, sizeof(cmd), "AT+TZONE=%ld\r\n", (long)s_tz_sec);
    (void)wifi_send_at(cmd, "OK", 2000U, rx, sizeof(rx));

    /* Enable SNTP against pool.ntp.org with a 24-hour (86400 s) refresh interval */
    (void)wifi_send_at("AT+NWSNTP=1,pool.ntp.org,86400\r\n", "OK", 3000U, rx, sizeof(rx));
    vTaskDelay(pdMS_TO_TICKS(1500)); /* give the module a moment to complete the NTP query */

    /* Try both AT+TIME=? and AT+TIME? syntax variants used across DA16600 firmware */
    memset(rx, 0, sizeof(rx));
    if (wifi_send_at("AT+TIME=?\r\n", "OK", 2000U, rx, sizeof(rx)) && parse_time(rx))
    {
        update_data_time();
        time_print();
        return true;
    }

    memset(rx, 0, sizeof(rx));
    if (wifi_send_at("AT+TIME?\r\n", "OK", 2000U, rx, sizeof(rx)) && parse_time(rx))
    {
        update_data_time();
        time_print();
        return true;
    }

    SEGGER_RTT_printf(0, "[TIME] Sync failed RX='%s'\r\n", rx);
    return false;
}

/* Advance the software clock by 'sec' seconds, rolling over minutes, hours, days, and years. */
void time_tick(uint32_t sec)
{
    uint32_t s = (uint32_t)s_sec + sec;
    s_sec = (uint8_t)(s % 60U);

    uint32_t m = (uint32_t)s_min + (s / 60U);
    s_min = (uint8_t)(m % 60U);

    uint32_t h = (uint32_t)s_hour + (m / 60U);
    s_hour = (uint8_t)(h % 24U);

    uint32_t days = h / 24U;
    while (days > 0U)
    {
        uint8_t md = month_days(s_year, s_month);
        if ((uint32_t)s_day + days <= (uint32_t)md)
        {
            s_day = (uint8_t)(s_day + days);
            days = 0U;
        }
        else
        {
            days -= (uint32_t)(md - s_day + 1U);
            s_day = 1U;
            s_month++;
            if (s_month > 12U)
            {
                s_month = 1U;
                s_year++;
            }
        }
    }

    update_data_time();
}

/* Print the current clock state to the SEGGER RTT debug console. */
void time_print(void)
{
    SEGGER_RTT_printf(0, "[TIME] now=%s | reboot=%s | synced=%s\r\n",
                      g_data.time,
                      g_data.last_reboot,
                      s_synced ? "true" : "false");
}
