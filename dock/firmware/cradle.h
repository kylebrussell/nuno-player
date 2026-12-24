#ifndef DOCK_CRADLE_H
#define DOCK_CRADLE_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

/* Only the front task samples the pins. The session may request power while
 * the front task is watching for a player to leave. */
typedef struct {
    atomic_bool attached;
    atomic_bool enough_power;
    uint8_t steps;
    uint8_t good_readings;
} Cradle;

/* Every 10 ms. The player's 5.1k pulls CC to 0.41 V or 0.98 V. Empty, it is
 * at 3.3 V. Let the plug settle for 150 ms on arrival, 30 ms on removal. */
static inline void Cradle_Sample(Cradle *cradle, uint32_t mv) {
    bool seen = mv >= 200u && mv <= 1600u;
    if (seen == atomic_load(&cradle->attached)) {
        cradle->steps = 0u;
    } else if (++cradle->steps >= (seen ? 15u : 3u)) {
        cradle->steps = 0u;
        atomic_store(&cradle->attached, seen);
    }
}

/* Require four good supply readings before offering more current. Fall
 * back to the default immediately if a reading is poor. */
static inline void Cradle_Supply(Cradle *cradle, bool enough) {
    if (!enough) {
        cradle->good_readings = 0u;
    } else if (cradle->good_readings < 4u) {
        cradle->good_readings++;
    }
    atomic_store(&cradle->enough_power, cradle->good_readings == 4u);
}

static inline bool Cradle_Power(const Cradle *cradle, bool wanted, bool resting) {
    return wanted && !resting && atomic_load(&cradle->attached);
}

#endif /* DOCK_CRADLE_H */
