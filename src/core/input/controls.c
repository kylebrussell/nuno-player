#include "nuno/controls.h"

#include "nuno/input.h"

#include <string.h>

#define DEBOUNCE_MS   15u
#define POWER_HOLD_MS 2500u

/* The buttons whose presses and releases are passed on. */
#define REPORTED_IN_THE_DARK ((uint8_t)(CONTROL_NEXT | CONTROL_PREV))
#define REPORTED ((uint8_t)(REPORTED_IN_THE_DARK | CONTROL_MENU | CONTROL_CENTER))

void Controls_Init(Controls *controls, uint8_t buttons_down) {
    memset(controls, 0, sizeof(*controls));
    controls->candidate = buttons_down;
    controls->stable = buttons_down;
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

ControlsOutput Controls_Update(Controls *controls, const ControlsInput *input,
                               bool screen_on, uint32_t now_ms) {
    ControlsOutput out = { false, false };

    if (input->buttons != controls->candidate) {
        controls->candidate = input->buttons;
        controls->candidate_ms = now_ms;
    }
    uint8_t pressed = 0u;
    uint8_t released = 0u;
    if (controls->candidate != controls->stable &&
        now_ms - controls->candidate_ms >= DEBOUNCE_MS) {
        pressed = (uint8_t)(controls->candidate & ~controls->stable);
        released = (uint8_t)(controls->stable & ~controls->candidate);
        controls->stable = controls->candidate;
    }

    if (input->hold) {
        /* A button still down when hold is released must not fire then. */
        controls->ignored = controls->stable;
        controls->play_armed = false;
        push_buttons(controls->reported, false, now_ms);
        controls->reported = 0u;
        ClickWheel_Reset(&controls->wheel);
        return out;
    }

    pressed &= (uint8_t)~controls->ignored;
    controls->ignored &= controls->stable;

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
        } else if (now_ms - controls->play_down_ms >= POWER_HOLD_MS) {
            controls->play_armed = false;
            out.power_off = true;
        }
    }

    if (input->wheel_fresh) {
        if (!input->wheel_touched) {
            controls->wheel_blocked = false;
            ClickWheel_Reset(&controls->wheel);
        } else if (controls->stable != 0u || !screen_on) {
            /* Pressing a button rocks the finger, and the touch that wakes the
             * screen should not also scroll. Wait for the finger to lift. */
            out.activity = out.activity || !screen_on;
            controls->wheel_blocked = true;
            ClickWheel_Reset(&controls->wheel);
        } else if (!controls->wheel_blocked) {
            int steps = ClickWheel_Update(&controls->wheel, true, input->north,
                                          input->east, input->south, input->west);
            if (steps != 0) {
                out.activity = true;
                push_scroll(steps, now_ms);
            }
        }
    }
    return out;
}
