/* sheets.h - HTTP POST client for logging telemetry and RFID events to Google Sheets. */
#ifndef SHEETS_H
#define SHEETS_H

#include <stdbool.h>
#include "data.h"

void sheets_init(const char *url);               /* set the Google Apps Script webhook URL       */
bool sheets_post(void);                          /* send a live telemetry snapshot as JSON       */
bool sheets_post_rfid(const rfid_session_t *s);  /* send a single RFID entry/exit log as JSON    */

#endif
