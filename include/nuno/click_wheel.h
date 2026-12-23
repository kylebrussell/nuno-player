#ifndef NUNO_CLICK_WHEEL_H
#define NUNO_CLICK_WHEEL_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Turns the four signals of a ring-shaped touch wheel into scroll steps.
 *
 * Opposite pads form two axes, so the finger's angle is atan2(east - west,
 * north - south): continuous all the way round with no seam. Movement is
 * accumulated and released one step at a time.
 */
typedef struct {
    float x;
    float y;
    float last_angle;
    float travel;
    bool  tracking;
    bool  scrolling;
} ClickWheel;

void ClickWheel_Reset(ClickWheel *wheel);

/* Feed one sample. Returns steps since the last call, positive = clockwise. */
int ClickWheel_Update(ClickWheel *wheel, bool touched,
                      int16_t north, int16_t east, int16_t south, int16_t west);

#endif /* NUNO_CLICK_WHEEL_H */
