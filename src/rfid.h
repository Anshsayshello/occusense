#ifndef RFID_H_
#define RFID_H_

#include <stdbool.h>
#include <stdint.h>

#define REG_VERSION        (0x37U)
#define RFID_MAX_INSIDE    (8U)
#define RFID_UID_STR_LEN   (21U)
#define RFID_GRACE_MS      (12000U)
#define RFID_EXIT_DELAY_MS (13000U)
#define RFID_AUTO_OUT_MS   (900000U)
#define RFID_LED_PIN       BSP_IO_PORT_05_PIN_00

typedef struct
{
    uint8_t size;
    uint8_t uidByte[10];
} rc522_uid_t;

typedef enum
{
    RFID_EVENT_NONE = 0,
    RFID_EVENT_ENTERED,
    RFID_EVENT_EXITED,
    RFID_EVENT_COOLDOWN,
    RFID_EVENT_FULL
} rfid_event_t;

void         rc522_pcd_init(void);
uint8_t      rc522_read_reg(uint8_t reg);
bool         rc522_picc_is_new_card_present(uint8_t *p_irq_out, uint8_t *p_err_out);
bool         rc522_picc_read_card_serial(rc522_uid_t *p_uid, uint8_t *p_irq_out, uint8_t *p_err_out);
void         rc522_format_uid_compact(const rc522_uid_t *p_uid, char *p_out, uint32_t out_cap);

void         rfid_occupancy_init(void);
rfid_event_t rfid_process_uid(const rc522_uid_t *p_uid);
void         rfid_session_tick(void);

#endif
