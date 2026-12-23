#include "nuno/click_wheel.h"

#include <math.h>
#include <string.h>

#define PI_F 3.14159265f

/* 24 steps per turn, close to the simulator's feel. */
#define STEP_RADIANS (2.0f * PI_F / 24.0f)

/* Extra travel before the first step, so that resting a finger on the wheel or
 * pressing one of the buttons under it does not nudge the selection. */
#define START_RADIANS (STEP_RADIANS * 1.5f)

/* Share of each new sample in the running position: at 100 samples a second
 * this removes jitter and lags by about one sample. */
#define SMOOTHING 0.5f

/* Below this the finger is lifting off, or centred, and the angle is noise. */
#define MIN_SIGNAL 8.0f

void ClickWheel_Reset(ClickWheel *wheel) {
    memset(wheel, 0, sizeof(*wheel));
}

int ClickWheel_Update(ClickWheel *wheel, bool touched,
                      int16_t north, int16_t east, int16_t south, int16_t west) {
    if (!touched) {
        ClickWheel_Reset(wheel);
        return 0;
    }

    float x = (float)east - (float)west;
    float y = (float)north - (float)south;
    if (!wheel->tracking) {
        if (sqrtf(x * x + y * y) < MIN_SIGNAL) {
            return 0;
        }
        wheel->x = x;
        wheel->y = y;
        wheel->last_angle = atan2f(x, y);
        wheel->tracking = true;
        return 0;
    }

    wheel->x += (x - wheel->x) * SMOOTHING;
    wheel->y += (y - wheel->y) * SMOOTHING;
    if (sqrtf(wheel->x * wheel->x + wheel->y * wheel->y) < MIN_SIGNAL) {
        return 0;
    }

    float angle = atan2f(wheel->x, wheel->y); /* 0 at the top, clockwise */
    float delta = angle - wheel->last_angle;
    if (delta > PI_F) {
        delta -= 2.0f * PI_F;
    } else if (delta < -PI_F) {
        delta += 2.0f * PI_F;
    }
    wheel->last_angle = angle;
    wheel->travel += delta;

    if (!wheel->scrolling) {
        if (fabsf(wheel->travel) < START_RADIANS) {
            return 0;
        }
        wheel->scrolling = true;
        wheel->travel = copysignf(STEP_RADIANS, wheel->travel);
    }

    int steps = (int)(wheel->travel / STEP_RADIANS);
    wheel->travel -= (float)steps * STEP_RADIANS;
    return steps;
}
