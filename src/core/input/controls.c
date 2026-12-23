#include "nuno/controls.h"

#include "nuno/apple_wheel.h"
#include "nuno/input.h"

#include <string.h>

#define POWER_HOLD_MS 2500u

/* The buttons whose presses and releases are passed on. */
#define REPORTED_IN_THE_DARK ((uint8_t)(CONTROL_NEXT | CONTROL_PREV))
#define REPORTED ((uint8_t)(REPORTED_IN_THE_DARK | CONTROL_MENU | CONTROL_CENTER))

void Controls_Init(Controls *controls, uint8_t buttons_down) {
    memset(controls, 0, sizeof(*controls));
    controls->buttons = buttons_down;
    controls->ignored = buttons_down;
}

static void push_tap(InputTapZone zone, bool pressed, uint32_t now_ms) {
    InputEvent event = { .type = INPUT_EVENT_TAP_ZONE, .timestamp_ms = now_ms };
    event.data.tap.zone = zone;
    event.data.tap.pressed = pressed;
    (void)Input_PushEvent(&event);
}

static void push_click(bool pressed, uint32_t now_ms) {
    InputEvent event = { .type = INPUT_EVENT_CLICK, .timestamp_ms = now_ms };
    event.data.click.pressed = pressed;
    (void)Input_PushEvent(&event);
}

static void push_buttons(uint8_t buttons, bool pressed, uint32_t now_ms) {
    if (buttons & CONTROL_NEXT) {
        push_tap(INPUT_TAP_ZONE_NEXT, pressed, now_ms);
    }
    if (buttons & CONTROL_PREV) {
        push_tap(INPUT_TAP_ZONE_PREV, pressed, now_ms);
    }
    if (buttons & CONTROL_MENU) {
        push_tap(INPUT_TAP_ZONE_MENU, pressed, now_ms);
    }
    if (buttons & CONTROL_CENTER) {
        push_click(pressed, now_ms);
    }
}

/* The UI moves one row per event, so a fast flick becomes several events. */
static void push_scroll(int steps, uint32_t now_ms) {
    InputEvent event = { .type = INPUT_EVENT_SCROLL, .timestamp_ms = now_ms };
    event.data.scroll.delta = (steps > 0) ? 1 : -1;
    for (int i = (steps > 0) ? steps : -steps; i > 0; --i) {
        (void)Input_PushEvent(&event);
    }
}

/* End any UI hold without turning a missing Play release into a tap. */
static void cancel(Controls *controls, uint32_t now_ms) {
    controls->buttons = 0u;
    controls->play_armed = false;
    push_buttons(controls->reported, false, now_ms);
    controls->reported = 0u;
    controls->wheel_blocked = false;
    ClickWheel_Reset(&controls->wheel);
}

static ControlsOutput update(Controls *controls, const ControlsInput *input,
                             bool screen_on, uint32_t now_ms, bool check_hold) {
    ControlsOutput out = { false, false };

    if (input->hold) {
        /* There are no button reports while the wheel is unpowered. */
        controls->ignored |= controls->buttons | input->buttons;
        cancel(controls, now_ms);
        return out;
    }

    uint8_t pressed = (uint8_t)(input->buttons & ~controls->buttons);
    uint8_t released = (uint8_t)(controls->buttons & ~input->buttons);
    controls->buttons = input->buttons;

    pressed &= (uint8_t)~controls->ignored;
    controls->ignored &= controls->buttons;

    if (pressed) {
        out.activity = true;
        uint8_t acting = pressed & (screen_on ? REPORTED : REPORTED_IN_THE_DARK);
        push_buttons(acting, true, now_ms);
        controls->reported |= acting;
        if (pressed & CONTROL_PLAY) {
            controls->play_armed = true;
            controls->play_down_ms = now_ms;
        }
    }

    push_buttons(controls->reported & released, false, now_ms);
    controls->reported &= (uint8_t)~released;
    /* Holding one of them keeps the screen lit. */
    out.activity = out.activity || controls->reported != 0u;

    /* Play acts on release because holding it means something else. */
    if (controls->play_armed) {
        if (released & CONTROL_PLAY) {
            controls->play_armed = false;
            push_tap(INPUT_TAP_ZONE_PLAY, true, now_ms);
        } else if (check_hold && now_ms - controls->play_down_ms >= POWER_HOLD_MS) {
            controls->play_armed = false;
            out.power_off = true;
        }
    }

    if (input->wheel_touched && (controls->buttons != 0u || !screen_on)) {
        /* Pressing a button rocks the finger, and the touch that wakes the screen
         * should not also scroll. Wait for the finger to lift. */
        out.activity = out.activity || !screen_on;
        controls->wheel_blocked = true;
        ClickWheel_Reset(&controls->wheel);
    } else if (!input->wheel_touched) {
        controls->wheel_blocked = false;
    }
    if (!controls->wheel_blocked) {
        int steps = ClickWheel_Update(&controls->wheel, input->wheel_touched,
                                      input->wheel_position, now_ms);
        if (steps != 0) {
            out.activity = true;
            push_scroll(steps, now_ms);
        }
    }
    return out;
}

ControlsOutput Controls_Update(Controls *controls, const ControlsInput *input,
                               bool screen_on, uint32_t now_ms) {
    return update(controls, input, screen_on, now_ms, true);
}

ControlsOutput Controls_PollWheel(Controls *controls, bool hold, bool screen_on, uint32_t now_ms) {
    AppleWheel_SetPower(!hold, now_ms);
    ControlsOutput total = { false, false };
    bool more;
    do {
        more = AppleWheel_Update(now_ms);
        AppleWheelState wheel = AppleWheel_GetState();
        if (!hold && !wheel.confirmed) {
            /* Start-up silence cannot release a button held across Hold. While
             * a report is in doubt, suspend Play's timer until confirmed or
             * cancelled. The driver clears the buttons on timeout. */
            if (AppleWheel_IsQuiet()) {
                cancel(controls, now_ms);
            }
            continue;
        }
        ControlsInput input = {
            .buttons = wheel.buttons,
            .hold = hold,
            .wheel_touched = wheel.touched,
            .wheel_position = wheel.position,
        };
        /* Check the hold duration only after draining any queued release. */
        ControlsOutput out = update(controls, &input, screen_on, now_ms, !more);
        total.activity |= out.activity;
        total.power_off |= out.power_off;
    } while (more);
    return total;
}
