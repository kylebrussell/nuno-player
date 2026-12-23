#ifndef NUNO_CLICK_WHEEL_H
#define NUNO_CLICK_WHEEL_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Turns the finger's position on the wheel, 0 to 95 clockwise, into scroll steps:
 * 24 per turn.
 */
typedef struct {
    bool     tracking;   /* `last` holds a position */
    bool     touched;
    bool     scrolling;  /* past the first step */
    uint8_t  last;
    int16_t  travel;     /* positions not yet turned into steps */
    uint32_t lifted_ms;
} ClickWheel;

void ClickWheel_Reset(ClickWheel *wheel);

/* Feed one reading. Returns steps since the last call, positive = clockwise. */
int ClickWheel_Update(ClickWheel *wheel, bool touched, uint8_t position, uint32_t now_ms);

#endif /* NUNO_CLICK_WHEEL_H */
