/* rfid.c - bit-banged SPI driver for the MFRC522 RFID reader + badge check-in/out logic.
 *
 * Talks to the RC522 reader over GPIO pins (software SPI), detects ISO14443A cards,
 * maintains the list of badges currently inside, and tracks door/motion confirmation
 * windows for each visit so comms_thread can log them to Google Sheets.
 */
#include "rfid.h"
#include "data.h"
#include "door.h"
#include "radar.h"
#include "pir.h"
#include "occupancy.h"
#include "hal_data.h"
#include "rtt/SEGGER_RTT.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

/* GPIO pins wired to the MFRC522 module */
#define RC522_SCK_PIN       BSP_IO_PORT_00_PIN_06
#define RC522_MOSI_PIN      BSP_IO_PORT_00_PIN_08
#define RC522_MISO_PIN      BSP_IO_PORT_01_PIN_13
#define RC522_CS_PIN        BSP_IO_PORT_00_PIN_04
#define RC522_RST_PIN       BSP_IO_PORT_00_PIN_13

/* MFRC522 internal register addresses */
#define REG_COMMAND         (0x01U)
#define REG_COM_IRQ         (0x04U)
#define REG_ERROR           (0x06U)
#define REG_FIFO_DATA       (0x09U)
#define REG_FIFO_LEVEL      (0x0AU)
#define REG_CONTROL         (0x0CU)
#define REG_BIT_FRAMING     (0x0DU)
#define REG_MODE            (0x11U)
#define REG_TX_MODE         (0x12U)
#define REG_RX_MODE         (0x13U)
#define REG_TX_CONTROL      (0x14U)
#define REG_TX_ASK          (0x15U)
#define REG_RF_CFG          (0x26U)
#define REG_T_MODE          (0x2AU)
#define REG_T_PRESCALER     (0x2BU)
#define REG_T_RELOAD_HI     (0x2CU)
#define REG_T_RELOAD_LO     (0x2DU)

/* MFRC522 commands & ISO14443A card commands */
#define CMD_IDLE            (0x00U)
#define CMD_TRANSCEIVE      (0x0CU)
#define CMD_SOFT_RESET      (0x0FU)
#define PICC_REQA           (0x26U)   /* wake / check for cards in the RF field */
#define PICC_ANTICOLL1      (0x93U)   /* anti-collision level 1 (reads 4-byte UID + BCC) */
#define NVB_ALL_BITS        (0x20U)   /* "number of valid bits" = 2 bytes sent, 0 extra bits */

typedef struct
{
    char       uid[RFID_UID_STR_LEN];
    TickType_t entered_tick;
} rfid_entry_t;

/* Active badges currently signed into the room */
static rfid_entry_t s_inside[RFID_MAX_INSIDE];
static size_t       s_inside_count = 0U;

/* ---------------- Bit-banged SPI helpers (SPI Mode 0) ---------------- */
static void sw_spi_delay_us(uint32_t us)
{
    R_BSP_SoftwareDelay(us, BSP_DELAY_UNITS_MICROSECONDS);
}

/* Clock out 1 byte on MOSI and simultaneously read 1 byte on MISO (MSB first). */
static uint8_t sw_spi_xfer_byte(uint8_t tx_byte)
{
    uint8_t rx_byte = 0U;

    for (uint8_t bit = 0U; bit < 8U; bit++)
    {
        bsp_io_level_t out_lvl = ((tx_byte & 0x80U) != 0U) ? BSP_IO_LEVEL_HIGH : BSP_IO_LEVEL_LOW;
        R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_MOSI_PIN, out_lvl);
        tx_byte <<= 1;

        sw_spi_delay_us(5U);
        R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_SCK_PIN, BSP_IO_LEVEL_HIGH);
        sw_spi_delay_us(5U);

        bsp_io_level_t in_lvl = BSP_IO_LEVEL_LOW;
        R_IOPORT_PinRead(&g_ioport_ctrl, RC522_MISO_PIN, &in_lvl);
        rx_byte = (uint8_t)((rx_byte << 1) | ((BSP_IO_LEVEL_HIGH == in_lvl) ? 1U : 0U));

        sw_spi_delay_us(5U);
        R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_SCK_PIN, BSP_IO_LEVEL_LOW);
        sw_spi_delay_us(5U);
    }

    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_MOSI_PIN, BSP_IO_LEVEL_LOW);
    return rx_byte;
}

/* Write a single byte to an RC522 register (SPI write address: bit 7 = 0, bits 6..1 = reg). */
static void rc522_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t addr_byte = (uint8_t)((reg << 1) & 0x7EU);

    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_CS_PIN, BSP_IO_LEVEL_LOW);
    sw_spi_delay_us(10U);
    (void) sw_spi_xfer_byte(addr_byte);
    (void) sw_spi_xfer_byte(val);
    sw_spi_delay_us(10U);
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_CS_PIN, BSP_IO_LEVEL_HIGH);
    sw_spi_delay_us(10U);
}

/* Read a single byte from an RC522 register (SPI read address: bit 7 = 1, bits 6..1 = reg). */
uint8_t rc522_read_reg(uint8_t reg)
{
    uint8_t addr_byte = (uint8_t)(((reg << 1) & 0x7EU) | 0x80U);
    uint8_t val       = 0U;

    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_CS_PIN, BSP_IO_LEVEL_LOW);
    sw_spi_delay_us(10U);
    (void) sw_spi_xfer_byte(addr_byte);
    val = sw_spi_xfer_byte(0x00U);
    sw_spi_delay_us(10U);
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_CS_PIN, BSP_IO_LEVEL_HIGH);
    sw_spi_delay_us(10U);

    return val;
}

static void rc522_set_bit_mask(uint8_t reg, uint8_t mask)
{
    rc522_write_reg(reg, (uint8_t)(rc522_read_reg(reg) | mask));
}

static void rc522_clear_bit_mask(uint8_t reg, uint8_t mask)
{
    rc522_write_reg(reg, (uint8_t)(rc522_read_reg(reg) & (uint8_t)(~mask)));
}

/* Enable the TX1 and TX2 RF antenna drivers if they aren't already on. */
static void rc522_antenna_on(void)
{
    uint8_t cur = rc522_read_reg(REG_TX_CONTROL);
    if ((cur & 0x03U) != 0x03U)
    {
        rc522_write_reg(REG_TX_CONTROL, (uint8_t)(cur | 0x03U));
    }
}

/* Reset and configure the RC522 reader chip (timer, modulation, gain, antenna). */
void rc522_pcd_init(void)
{
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_CS_PIN, BSP_IO_LEVEL_HIGH);
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_SCK_PIN, BSP_IO_LEVEL_LOW);
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_MOSI_PIN, BSP_IO_LEVEL_LOW);

    /* Pulse or release hardware reset pin */
    bsp_io_level_t rst_lvl = BSP_IO_LEVEL_HIGH;
    R_IOPORT_PinRead(&g_ioport_ctrl, RC522_RST_PIN, &rst_lvl);

    if (BSP_IO_LEVEL_LOW == rst_lvl)
    {
        R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_RST_PIN, BSP_IO_LEVEL_HIGH);
        vTaskDelay(pdMS_TO_TICKS(50U));
    }
    else
    {
        R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_RST_PIN, BSP_IO_LEVEL_LOW);
        vTaskDelay(pdMS_TO_TICKS(10U));
        R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_RST_PIN, BSP_IO_LEVEL_HIGH);
        vTaskDelay(pdMS_TO_TICKS(50U));
    }

    rc522_write_reg(REG_COMMAND, CMD_SOFT_RESET);
    vTaskDelay(pdMS_TO_TICKS(50U));

    /* Configure internal 25 ms timeout timer (f_timer = 13.56 MHz / (2*169+1) = 40 kHz, reload 1000) */
    rc522_write_reg(REG_T_MODE, 0x80U);
    rc522_write_reg(REG_T_PRESCALER, 0xA9U);
    rc522_write_reg(REG_T_RELOAD_HI, 0x03U);
    rc522_write_reg(REG_T_RELOAD_LO, 0xE8U);

    rc522_write_reg(REG_TX_ASK, 0x40U);   /* force 100% ASK modulation for ISO14443A */
    rc522_write_reg(REG_MODE, 0x3DU);     /* CRC preset 0x6363 */
    rc522_write_reg(REG_TX_MODE, 0x00U);  /* 106 kbps TX */
    rc522_write_reg(REG_RX_MODE, 0x00U);  /* 106 kbps RX */
    rc522_write_reg(REG_RF_CFG, 0x70U);   /* max receiver gain (48 dB) */

    rc522_antenna_on();
}

/* Send bytes via the RC522 FIFO to a card and wait for its RF response. */
static int rc522_transceive(const uint8_t *p_in, uint8_t in_len, uint8_t tx_last_bits,
                            uint8_t *p_out, uint8_t *p_out_len,
                            uint8_t *p_irq_out, uint8_t *p_err_out)
{
    rc522_write_reg(REG_COMMAND, CMD_IDLE);
    rc522_write_reg(REG_COM_IRQ, 0x7FU);                /* clear all pending IRQ flags */
    rc522_set_bit_mask(REG_CONTROL, 0x80U);             /* flush the FIFO buffer */
    rc522_write_reg(REG_BIT_FRAMING, tx_last_bits & 0x07U);

    for (uint8_t i = 0U; i < in_len; i++)
    {
        rc522_write_reg(REG_FIFO_DATA, p_in[i]);
    }

    rc522_write_reg(REG_COMMAND, CMD_TRANSCEIVE);
    rc522_set_bit_mask(REG_BIT_FRAMING, 0x80U);         /* StartSend = 1 */

    /* Wait for RxIRq (0x20), IdleIRq (0x10), or TimerIRq (0x01) */
    uint8_t irq = 0U;
    for (uint32_t i = 0U; i < 100U; i++)
    {
        irq = rc522_read_reg(REG_COM_IRQ);
        if ((irq & 0x31U) != 0U)
        {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(1U));
    }

    rc522_clear_bit_mask(REG_BIT_FRAMING, 0x80U);       /* StartSend = 0 */

    uint8_t err = rc522_read_reg(REG_ERROR);
    if (NULL != p_irq_out)
    {
        *p_irq_out = irq;
    }
    if (NULL != p_err_out)
    {
        *p_err_out = err;
    }

    /* Check BufferOvfl, CollErr, ParityErr, ProtocolErr */
    if ((err & 0x1BU) != 0U)
    {
        return -1;
    }

    uint8_t fifo_len = rc522_read_reg(REG_FIFO_LEVEL);
    if ((fifo_len == 0U) || (fifo_len > *p_out_len))
    {
        return -2;
    }

    for (uint8_t i = 0U; i < fifo_len; i++)
    {
        p_out[i] = rc522_read_reg(REG_FIFO_DATA);
    }

    *p_out_len = fifo_len;
    return 0;
}

/* Send a 7-bit REQA command; returns true if a card answers with a 2-byte ATQA. */
bool rc522_picc_is_new_card_present(uint8_t *p_irq_out, uint8_t *p_err_out)
{
    uint8_t reqa     = PICC_REQA;
    uint8_t atqa[2]  = { 0U, 0U };
    uint8_t atqa_len = (uint8_t) sizeof(atqa);

    return (0 == rc522_transceive(&reqa, 1U, 7U, atqa, &atqa_len, p_irq_out, p_err_out)) && (atqa_len == 2U);
}

/* Run anti-collision level 1 to read a 4-byte card UID and verify its BCC checksum. */
bool rc522_picc_read_card_serial(rc522_uid_t *p_uid, uint8_t *p_irq_out, uint8_t *p_err_out)
{
    uint8_t cmd[2]  = { PICC_ANTICOLL1, NVB_ALL_BITS };
    uint8_t buf[5]  = { 0U };
    uint8_t buf_len = (uint8_t) sizeof(buf);

    if ((0 != rc522_transceive(cmd, 2U, 0U, buf, &buf_len, p_irq_out, p_err_out)) || (buf_len < 5U))
    {
        return false;
    }

    /* Byte 4 is the XOR checksum (BCC) of UID bytes 0..3 */
    uint8_t bcc = (uint8_t)(buf[0] ^ buf[1] ^ buf[2] ^ buf[3]);
    if (bcc != buf[4])
    {
        return false;
    }

    p_uid->size = 4U;
    for (uint8_t i = 0U; i < 4U; i++)
    {
        p_uid->uidByte[i] = buf[i];
    }

    return true;
}

/* Format UID bytes into an uppercase hex string with no separators (e.g. "A1B2C3D4"). */
void rc522_format_uid_compact(const rc522_uid_t *p_uid, char *p_out, uint32_t out_cap)
{
    uint32_t idx = 0U;
    for (uint8_t i = 0U; (i < p_uid->size) && ((idx + 2U) < out_cap); i++)
    {
        static const char hex[] = "0123456789ABCDEF";
        p_out[idx++] = hex[(p_uid->uidByte[i] >> 4) & 0x0FU];
        p_out[idx++] = hex[p_uid->uidByte[i] & 0x0FU];
    }
    if (idx < out_cap)
    {
        p_out[idx] = '\0';
    }
}

/* ---------------- Occupancy & session tracking ---------------- */

/* Copy the active UID list and badge count into shared g_data. */
static void rfid_sync_g_data(void)
{
    char   joined[sizeof(g_data.rfids)] = { 0 };
    size_t pos                         = 0U;

    for (size_t i = 0U; i < s_inside_count; i++)
    {
        int n = snprintf(&joined[pos],
                         sizeof(joined) - pos,
                         (0U == i) ? "%s" : ",%s",
                         s_inside[i].uid);
        if (n <= 0)
        {
            break;
        }
        if ((size_t)n >= (sizeof(joined) - pos))
        {
            pos = sizeof(joined) - 1U;
            break;
        }
        pos += (size_t)n;
    }

    if (data_lock(100U))
    {
        snprintf(g_data.rfids, sizeof(g_data.rfids), "%s", joined);
        g_data.people = (uint32_t)s_inside_count;
        data_unlock();
    }
}

/* Create or update a g_sessions entry when a badge taps in or out. */
static void rfid_session_on_tap(const char *uid, bool is_entry)
{
    if (!data_lock(50U))
    {
        return;
    }

    int idx      = -1;
    int free_idx = -1;

    for (int i = 0; i < (int)MAX_RFID_SESSIONS; i++)
    {
        if ((SESS_IDLE != g_sessions[i].state) && (0 == strcmp(g_sessions[i].uid, uid)))
        {
            idx = i;
            break;
        }
        if ((SESS_IDLE == g_sessions[i].state) && (free_idx < 0))
        {
            free_idx = i;
        }
    }

    if (is_entry && (idx < 0) && (free_idx >= 0))
    {
        /* New check-in: wait RFID_GRACE_MS to record door/motion confirmation */
        rfid_session_t *s = &g_sessions[free_idx];
        memset(s, 0, sizeof(*s));
        snprintf(s->uid, sizeof(s->uid), "%s", uid);
        snprintf(s->in_time, sizeof(s->in_time), "%s", g_data.time);
        s->state    = SESS_WAIT_IN;
        s->tap_tick = xTaskGetTickCount();
        s->sent_ok  = true; /* don't upload until the grace window finishes */
    }
    else if (!is_entry && (idx >= 0) && (SESS_INSIDE == g_sessions[idx].state))
    {
        /* Check-out tap: wait RFID_GRACE_MS to verify door/exit before uploading */
        rfid_session_t *s = &g_sessions[idx];
        snprintf(s->out_time, sizeof(s->out_time), "%s", g_data.time);
        s->out_door   = false;
        s->out_sensor = false;
        s->state      = SESS_WAIT_OUT;
        s->tap_tick   = xTaskGetTickCount();
        s->sent_ok    = true;
    }

    data_unlock();
}

/* Called ~1 Hz by control_thread to advance grace windows and handle empty-room auto-exit. */
void rfid_session_tick(void)
{
    static TickType_t s_empty_since    = 0U;
    static bool       s_empty_tracking = false;

    TickType_t  now      = xTaskGetTickCount();
    bool        door_now = door_open();
    bool        sens_now = radar_present() || pir_motion();
    occ_state_t st       = occupancy_get_state();

    if (!data_lock(50U))
    {
        return;
    }

    for (uint8_t i = 0U; i < MAX_RFID_SESSIONS; i++)
    {
        rfid_session_t *s = &g_sessions[i];

        if (SESS_WAIT_IN == s->state)
        {
            /* Latch whether door opened or motion was seen during the entry grace period */
            if (door_now) { s->in_door   = true; }
            if (sens_now) { s->in_sensor = true; }

            if ((now - s->tap_tick) >= pdMS_TO_TICKS(RFID_GRACE_MS))
            {
                s->state   = SESS_INSIDE;
                s->rev++;
                s->sent_ok = false; /* flag for comms_thread to post to Google Sheets */
            }
        }
        else if (SESS_WAIT_OUT == s->state)
        {
            if (door_now) { s->out_door = true; }
            if ((OCC_VACATING == st) || (OCC_EMPTY == st) || !radar_present())
            {
                s->out_sensor = true;
            }

            if ((now - s->tap_tick) >= pdMS_TO_TICKS(RFID_GRACE_MS))
            {
                s->state   = SESS_EXITED;
                s->rev++;
                s->sent_ok = false; /* flag for comms_thread to post exit log */
            }
        }
    }

    /* If the room stays OCC_EMPTY for RFID_AUTO_OUT_MS, auto-sign out forgotten badges */
    bool do_auto_out = false;
    if ((OCC_EMPTY == st) && (s_inside_count > 0U))
    {
        if (!s_empty_tracking)
        {
            s_empty_since    = now;
            s_empty_tracking = true;
        }
        else if ((now - s_empty_since) >= pdMS_TO_TICKS(RFID_AUTO_OUT_MS))
        {
            do_auto_out      = true;
            s_empty_tracking = false;
        }
    }
    else
    {
        s_empty_tracking = false;
    }

    if (do_auto_out)
    {
        for (uint8_t i = 0U; i < MAX_RFID_SESSIONS; i++)
        {
            rfid_session_t *s = &g_sessions[i];
            if (SESS_INSIDE == s->state)
            {
                snprintf(s->out_time, sizeof(s->out_time), "%s", g_data.time);
                s->out_door   = false;
                s->out_sensor = true;
                s->state      = SESS_AUTO_OUT;
                s->rev++;
                s->sent_ok    = false;
            }
        }

        memset(s_inside, 0, sizeof(s_inside));
        s_inside_count  = 0U;
        g_data.rfids[0] = '\0';
        g_data.people   = 0U;
        SEGGER_RTT_printf(0, "[RFID] Room empty timeout -> AUTO_OUT\r\n");
    }

    data_unlock();
}

/* Clear the inside badge list at startup. */
void rfid_occupancy_init(void)
{
    memset(s_inside, 0, sizeof(s_inside));
    s_inside_count = 0U;
    rfid_sync_g_data();
}

/* Toggle a tapped card between inside and outside, respecting cooldown and capacity. */
rfid_event_t rfid_process_uid(const rc522_uid_t *p_uid)
{
    if (NULL == p_uid)
    {
        return RFID_EVENT_NONE;
    }

    char uid_str[RFID_UID_STR_LEN] = { 0 };
    rc522_format_uid_compact(p_uid, uid_str, (uint32_t) sizeof(uid_str));
    if ('\0' == uid_str[0])
    {
        return RFID_EVENT_NONE;
    }

    TickType_t now       = xTaskGetTickCount();
    TickType_t min_ticks = pdMS_TO_TICKS(RFID_EXIT_DELAY_MS);

    /* Check if this UID is already checked in -> process check-out */
    for (size_t i = 0U; i < s_inside_count; i++)
    {
        if (0 == strcmp(s_inside[i].uid, uid_str))
        {
            /* Ignore accidental double-taps immediately after entry */
            if ((now - s_inside[i].entered_tick) < min_ticks)
            {
                SEGGER_RTT_printf(0, "[RFID] '%s' tapped too soon, ignoring\r\n", uid_str);
                return RFID_EVENT_COOLDOWN;
            }

            /* Remove badge by shifting remaining entries left */
            for (size_t j = i; j < (s_inside_count - 1U); j++)
            {
                s_inside[j] = s_inside[j + 1U];
            }
            memset(&s_inside[s_inside_count - 1U], 0, sizeof(rfid_entry_t));
            s_inside_count--;

            rfid_sync_g_data();
            rfid_session_on_tap(uid_str, false);
            SEGGER_RTT_printf(0, "[RFID] Removed '%s' (count=%u)\r\n",
                              uid_str, (unsigned int)s_inside_count);
            return RFID_EVENT_EXITED;
        }
    }

    /* Not inside yet -> process check-in if there is room */
    if (s_inside_count >= RFID_MAX_INSIDE)
    {
        SEGGER_RTT_printf(0, "[RFID] Full, skip '%s'\r\n", uid_str);
        return RFID_EVENT_FULL;
    }

    snprintf(s_inside[s_inside_count].uid, RFID_UID_STR_LEN, "%s", uid_str);
    s_inside[s_inside_count].uid[RFID_UID_STR_LEN - 1U] = '\0';
    s_inside[s_inside_count].entered_tick = now;
    s_inside_count++;

    rfid_sync_g_data();
    rfid_session_on_tap(uid_str, true);
    SEGGER_RTT_printf(0, "[RFID] Added '%s' (count=%u)\r\n",
                      uid_str, (unsigned int)s_inside_count);
    return RFID_EVENT_ENTERED;
}
