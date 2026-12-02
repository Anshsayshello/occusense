/* climate.h - latest HS4001 reading, published by control_thread.
 * Values are in hundredths: 2643 means 26.43 C / 26.43 %RH.
 */
#ifndef CLIMATE_H
#define CLIMATE_H

#include <stdint.h>
#include <stdbool.h>

bool    climate_valid(void);          /* false until the first good reading */
int32_t climate_temp_c100(void);      /* temperature x 100                  */
int32_t climate_rh_c100(void);        /* relative humidity x 100            */

#endif /* CLIMATE_H */
