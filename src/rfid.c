#include "rfid.h"
#include "data.h"
#include "hal_data.h"
#include "rtt/SEGGER_RTT.h"
#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>
#include <string.h>

#define RC522_SCK_PIN    BSP_IO_PORT_00_PIN_06
#define RC522_MOSI_PIN   BSP_IO_PORT_00_PIN_08
#define RC522_MISO_PIN   BSP_IO_PORT_01_PIN_13
#define RC522_CS_PIN     BSP_IO_PORT_03_PIN_01
#define RC522_RST_PIN    BSP_IO_PORT_04_PIN_09

/* MFRC522 Registers (Datasheet Section 9.2) */
#define REG_COMMAND      (0x01U)
#define REG_COM_IRQ      (0x04U)
#define REG_ERROR        (0x06U)
#define REG_FIFO_DATA    (0x09U)
#define REG_FIFO_LEVEL   (0x0AU)
#define REG_CONTROL      (0x0CU)
#define REG_BIT_FRAMING  (0x0DU)
#define REG_MODE         (0x11U)
#define REG_TX_MODE      (0x12U)
#define REG_RX_MODE      (0x13U)
#define REG_TX_CONTROL   (0x14U)
#define REG_TX_ASK       (0x15U)
#define REG_RF_CFG       (0x26U)
#define REG_T_MODE       (0x2AU)
#define REG_T_PRESCALER  (0x2BU)
#define REG_T_RELOAD_HI  (0x2CU)
#define REG_T_RELOAD_LO  (0x2DU)

/* MFRC522 Commands & ISO/IEC 14443A Commands */
#define CMD_IDLE         (0x00U)
#define CMD_TRANSCEIVE   (0x0CU)
#define CMD_SOFT_RESET   (0x0FU)
#define PICC_REQA        (0x26U)
#define PICC_ANTICOLL1   (0x93U)
#define NVB_ALL_BITS     (0x20U)

typedef struct
{
    char       uid[RFID_UID_STR_LEN];
    TickType_t entered_tick;
} rfid_entry_t;

static rfid_entry_t s_inside[RFID_MAX_INSIDE];
static size_t       s_inside_count = 0U;

static void sw_spi_delay_us(uint32_t us)
{
    R_BSP_SoftwareDelay(us, BSP_DELAY_UNITS_MICROSECONDS);
}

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

uint8_t rc522_read_reg(uint8_t reg)
{
    uint8_t addr_byte = (uint8_t)(((reg << 1) & 0x7EU) | 0x80U);
    uint8_t val = 0U;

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

static void rc522_antenna_on(void)
{
    uint8_t cur = rc522_read_reg(REG_TX_CONTROL);
    if ((cur & 0x03U) != 0x03U)
    {
        rc522_write_reg(REG_TX_CONTROL, (uint8_t)(cur | 0x03U));
    }
}

void rc522_pcd_init(void)
{
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_CS_PIN, BSP_IO_LEVEL_HIGH);
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_SCK_PIN, BSP_IO_LEVEL_LOW);
    R_IOPORT_PinWrite(&g_ioport_ctrl, RC522_MOSI_PIN, BSP_IO_LEVEL_LOW);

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

    rc522_write_reg(REG_T_MODE, 0x80U);
    rc522_write_reg(REG_T_PRESCALER, 0xA9U);
    rc522_write_reg(REG_T_RELOAD_HI, 0x03U);
    rc522_write_reg(REG_T_RELOAD_LO, 0xE8U);

    rc522_write_reg(REG_TX_ASK, 0x40U);
    rc522_write_reg(REG_MODE, 0x3DU);
    rc522_write_reg(REG_TX_MODE, 0x00U);
    rc522_write_reg(REG_RX_MODE, 0x00U);
    rc522_write_reg(REG_RF_CFG, 0x70U);

    rc522_antenna_on();
}

static int rc522_transceive(const uint8_t *p_in, uint8_t in_len, uint8_t tx_last_bits,
                            uint8_t *p_out, uint8_t *p_out_len,
                            uint8_t *p_irq_out, uint8_t *p_err_out)
{
    rc522_write_reg(REG_COMMAND, CMD_IDLE);
    rc522_write_reg(REG_COM_IRQ, 0x7FU);
    rc522_set_bit_mask(REG_CONTROL, 0x80U);
    rc522_write_reg(REG_BIT_FRAMING, tx_last_bits & 0x07U);

    for (uint8_t i = 0U; i < in_len; i++)
    {
        rc522_write_reg(REG_FIFO_DATA, p_in[i]);
    }

    rc522_write_reg(REG_COMMAND, CMD_TRANSCEIVE);
    rc522_set_bit_mask(REG_BIT_FRAMING, 0x80U);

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

    rc522_clear_bit_mask(REG_BIT_FRAMING, 0x80U);

    uint8_t err = rc522_read_reg(REG_ERROR);
    if (NULL != p_irq_out)
    {
        *p_irq_out = irq;
    }
    if (NULL != p_err_out)
    {
        *p_err_out = err;
    }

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

bool rc522_picc_is_new_card_present(uint8_t *p_irq_out, uint8_t *p_err_out)
{
    uint8_t reqa = PICC_REQA;
    uint8_t atqa[2] = { 0U, 0U };
    uint8_t atqa_len = (uint8_t) sizeof(atqa);

    return (0 == rc522_transceive(&reqa, 1U, 7U, atqa, &atqa_len, p_irq_out, p_err_out)) && (atqa_len == 2U);
}

bool rc522_picc_read_card_serial(rc522_uid_t *p_uid, uint8_t *p_irq_out, uint8_t *p_err_out)
{
    uint8_t cmd[2] = { PICC_ANTICOLL1, NVB_ALL_BITS };
    uint8_t buf[5] = { 0U };
    uint8_t buf_len = (uint8_t) sizeof(buf);

    if ((0 != rc522_transceive(cmd, 2U, 0U, buf, &buf_len, p_irq_out, p_err_out)) || (buf_len < 5U))
    {
        return false;
    }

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

static void rfid_sync_g_data(void)
{
    char joined[sizeof(g_data.rfids)] = { 0 };
    size_t pos = 0U;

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
        snprintf(g_data.state,
                 sizeof(g_data.state),
                 "%s",
                 (s_inside_count > 0U) ? "Occupied" : "Empty");
        data_unlock();
    }
}

void rfid_occupancy_init(void)
{
    memset(s_inside, 0, sizeof(s_inside));
    s_inside_count = 0U;
    rfid_sync_g_data();
}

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

    TickType_t now = xTaskGetTickCount();
    TickType_t min_ticks = pdMS_TO_TICKS(RFID_EXIT_DELAY_MS);

    for (size_t i = 0U; i < s_inside_count; i++)
    {
        if (0 == strcmp(s_inside[i].uid, uid_str))
        {
            if ((now - s_inside[i].entered_tick) < min_ticks)
            {
                SEGGER_RTT_printf(0, "[RFID] '%s' tapped too soon, ignoring\r\n", uid_str);
                return RFID_EVENT_COOLDOWN;
            }

            for (size_t j = i; j < (s_inside_count - 1U); j++)
            {
                s_inside[j] = s_inside[j + 1U];
            }
            memset(&s_inside[s_inside_count - 1U], 0, sizeof(rfid_entry_t));
            s_inside_count--;

            rfid_sync_g_data();
            SEGGER_RTT_printf(0, "[RFID] Removed '%s' (count=%u)\r\n",
                              uid_str, (unsigned int)s_inside_count);
            return RFID_EVENT_EXITED;
        }
    }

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
    SEGGER_RTT_printf(0, "[RFID] Added '%s' (count=%u)\r\n",
                      uid_str, (unsigned int)s_inside_count);
    return RFID_EVENT_ENTERED;
}
