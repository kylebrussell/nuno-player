#ifndef NUNO_CONTROLS_H
#define NUNO_CONTROLS_H

#include "nuno/click_wheel.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * The player's controls: five buttons under the wheel, the wheel itself and the
 * hold switch. Raw readings go in; debounced events come out through
 * Input_PushEvent(). No hardware access, so the behaviour is testable off the
 * device.
 */

enum {
    CONTROL_MENU   = 1u << 0,
    CONTROL_NEXT   = 1u << 1,
    CONTROL_PLAY   = 1u << 2,
    CONTROL_PREV   = 1u << 3,
    CONTROL_CENTER = 1u << 4,
};

typedef struct {
    uint8_t buttons;      /* CONTROL_* bits, 1 = pressed */
    bool    hold;
    bool    wheel_fresh;  /* the wheel fields below are a new sample */
    bool    wheel_touched;
    int16_t north;
    int16_t east;
    int16_t south;
    int16_t west;
} ControlsInput;

typedef struct {
    bool activity;   /* the user did something: light the screen */
    bool power_off;  /* Play was held down */
} ControlsOutput;

typedef struct {
    ClickWheel wheel;
    uint8_t  candidate;
    uint8_t  stable;
    uint8_t  ignored;      /* pressed before we were listening */
    uint8_t  reported;     /* presses passed on whose release is still to come */
    uint32_t candidate_ms;
    uint32_t play_down_ms;
    bool     play_armed;
    bool     wheel_blocked;
} Controls;

/* Buttons already down, such as the Play press that switched the player on, are
 * ignored until released. */
void Controls_Init(Controls *controls, uint8_t buttons_down);

/* Call about every 10 ms. While the screen is dark, Menu, Centre and the wheel
 * only wake it; Play, Next and Previous always act. */
ControlsOutput Controls_Update(Controls *controls, const ControlsInput *input,
                               bool screen_on, uint32_t now_ms);

#endif /* NUNO_CONTROLS_H */
