#ifndef NUNO_CONTROLS_H
#define NUNO_CONTROLS_H

#include "nuno/click_wheel.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * The player's controls: five buttons under the wheel, the wheel itself and the
 * hold switch. Readings go in; events come out through Input_PushEvent(). The
 * buttons need no debouncing: the wheel reports them at most every 15 ms.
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
    bool    wheel_touched;
    uint8_t wheel_position; /* 0 to 95, clockwise from Menu */
} ControlsInput;

typedef struct {
    bool activity;   /* the user did something: light the screen */
    bool power_off;  /* Play was held down */
} ControlsOutput;

typedef struct {
    ClickWheel wheel;
    uint8_t  buttons;      /* as of the last update */
    uint8_t  ignored;      /* pressed before we were listening */
    uint8_t  reported;     /* presses passed on whose release is still to come */
    uint32_t play_down_ms;
    bool     play_armed;
    bool     wheel_blocked;
} Controls;

/* Buttons already down, such as the Play press that switched the player on, are
 * ignored until released. */
void Controls_Init(Controls *controls, uint8_t buttons_down);

/* Call about every 10 ms, and for every word from the wheel. While the screen is dark, Menu, Centre and the wheel
 * only wake it; Play, Next and Previous always act. */
ControlsOutput Controls_Update(Controls *controls, const ControlsInput *input,
                               bool screen_on, uint32_t now_ms);

/* Apply Hold to the wheel's power and process all reports since the last poll. */
ControlsOutput Controls_PollWheel(Controls *controls, bool hold, bool screen_on, uint32_t now_ms);

#endif /* NUNO_CONTROLS_H */
