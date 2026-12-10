/* rfid.h - MFRC522 (RC522) RFID reader driver and room badge-occupancy tracker. */
#ifndef RFID_H_
#define RFID_H_

#include <stdbool.h>
#include <stdint.h>

#define REG_VERSION        (0x37U)      /* RC522 chip version register (expect 0x92/0xB2/0x88) */
#define RFID_MAX_INSIDE    (8U)         /* max number of badges tracked inside at once         */
#define RFID_UID_STR_LEN   (21U)        /* max hex UID string length (10 bytes * 2 + NUL)      */
#define RFID_GRACE_MS      (12000U)     /* window after tap to observe door/motion sensors     */
#define RFID_EXIT_DELAY_MS (13000U)     /* min time after entry before same card can tap out   */
#define RFID_AUTO_OUT_MS   (45000U)    /* 15 min empty-room timeout -> auto check-out badges  */
#define RFID_LED_PIN       BSP_IO_PORT_05_PIN_00 /* status LED blinked on card tap              */

/* Raw UID bytes read from an ISO14443A card/tag. */
typedef struct
{
    uint8_t size;
    uint8_t uidByte[10];
} rc522_uid_t;

/* Result of processing a card tap against the inside list. */
typedef enum
{
    RFID_EVENT_NONE = 0,
    RFID_EVENT_ENTERED,                 /* badge added to inside list                          */
    RFID_EVENT_EXITED,                  /* badge removed from inside list                      */
    RFID_EVENT_COOLDOWN,                /* tapped again too soon after entering; ignored       */
    RFID_EVENT_FULL                     /* inside list is full (RFID_MAX_INSIDE reached)       */
} rfid_event_t;

/* Low-level RC522 hardware functions */
void         rc522_pcd_init(void);
uint8_t      rc522_read_reg(uint8_t reg);
bool         rc522_picc_is_new_card_present(uint8_t *p_irq_out, uint8_t *p_err_out);
bool         rc522_picc_read_card_serial(rc522_uid_t *p_uid, uint8_t *p_irq_out, uint8_t *p_err_out);
void         rc522_format_uid_compact(const rc522_uid_t *p_uid, char *p_out, uint32_t out_cap);

/* High-level occupancy & session tracking functions */
void         rfid_occupancy_init(void);
rfid_event_t rfid_process_uid(const rc522_uid_t *p_uid);
void         rfid_session_tick(void);

#endif
