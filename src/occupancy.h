/* occupancy.h - public interface of the occupancy state machine (occup_thread).
 *
 * Other threads (e.g. comms_thread for MQTT) include this header to read the
 * current room state. The state machine itself lives in occup_thread_entry.c;
 * only occup_thread ever changes the state.
 */
#ifndef OCCUPANCY_H
#define OCCUPANCY_H

typedef enum
{
    OCC_EMPTY = 0,      /* nobody in the room, loads off                         */
    OCC_ENTERING,       /* door/PIR/radar triggered, waiting to confirm a person */
    OCC_OCCUPIED,       /* someone is in the room                                */
    OCC_VACATING        /* looks empty, counting down before switching off       */
} occ_state_t;

/* Current room state. Safe to call from any thread: the state is a single
 * 32-bit value, so reading it is atomic on this Cortex-M33. */
occ_state_t occupancy_get_state(void);

/* Human-readable state name: "EMPTY", "ENTERING", "OCCUPIED" or "VACATING". */
const char * occupancy_state_name(occ_state_t state);

#endif /* OCCUPANCY_H */
