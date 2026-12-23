#include "nuno/click_wheel.h"

#include <stdlib.h>
#include <string.h>

#define POSITIONS 96
#define STEP      4 /* positions, so 24 steps per turn */

/* Extra travel before the first step, so that resting a finger on the wheel or
 * pressing one of the buttons under it does not nudge the selection. */
#define START     6

/* A moving finger can lose contact for an instant. Close enough in time and
 * place, it is still the same stroke. */
#define SKIP_MS   150u
#define SKIP_MAX  12

void ClickWheel_Reset(ClickWheel *wheel) {
    memset(wheel, 0, sizeof(*wheel));
}

int ClickWheel_Update(ClickWheel *wheel, bool touched, uint8_t position, uint32_t now_ms) {
    if (!touched) {
        if (wheel->touched) {
            wheel->touched = false;
            wheel->lifted_ms = now_ms;
        } else if (wheel->tracking && now_ms - wheel->lifted_ms >= SKIP_MS) {
            ClickWheel_Reset(wheel);
        }
        return 0;
    }

    /* The shorter way round. */
    int moved = ((int)position - wheel->last + POSITIONS + POSITIONS / 2) % POSITIONS - POSITIONS / 2;
    bool landed = !wheel->touched;
    if (!wheel->tracking ||
        (landed && (now_ms - wheel->lifted_ms >= SKIP_MS || abs(moved) > SKIP_MAX))) {
        ClickWheel_Reset(wheel);
        wheel->tracking = true;
        moved = 0;
    }
    wheel->touched = true;
    wheel->last = position;
    wheel->travel = (int16_t)(wheel->travel + moved);

    if (!wheel->scrolling) {
        if (abs(wheel->travel) < START) {
            return 0;
        }
        wheel->scrolling = true;
        wheel->travel = (int16_t)(wheel->travel + ((wheel->travel > 0) ? STEP - START : START - STEP));
    }

    int steps = wheel->travel / STEP;
    wheel->travel = (int16_t)(wheel->travel - steps * STEP);
    return steps;
}
