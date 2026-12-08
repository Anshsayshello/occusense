#ifndef SHEETS_H
#define SHEETS_H

#include <stdbool.h>
#include "data.h"

void sheets_init(const char *url);
bool sheets_post(void);
bool sheets_post_rfid(const rfid_session_t *s);

#endif
