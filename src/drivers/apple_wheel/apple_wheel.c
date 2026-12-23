#include "nuno/apple_wheel.h"

#include "nuno/controls.h"
#include "nuno/platform.h"

#include <string.h>

/* It sends filler for a moment after power-up. */
#define START_MS 50u

/* A word takes 0.6 ms to send and the next one starts 15 ms later, so this long
 * after a bad one the line is most likely idle. If not, the next attempt will do. */
#define REALIGN_MS 2u

/* A garbled word may have been the one that said a button was released. */
#define DOUBT_MS 300u

/* A finger that never moves is not worth staying awake for, and this also covers
 * a lost "lifted" word. */
#define STILL_MS 2000u

#define WORD_FIXED_MASK  0x800000FFu
#define WORD_STATE       0x8000001Au
#define WORD_OTHER       0x8000003Au /* answers to commands, which we never send */
#define WORD_EMPTY       0xFFFFFFFFu
#define WORD_TOUCHED     0x40000000u

static struct {
    AppleWheelState state;
    bool powered;
    bool listening;
    bool misaligned;
    bool in_doubt;
    uint32_t powered_ms;
    uint32_t bad_ms;
    uint32_t doubt_ms;
    uint32_t last_ms;
} s_wheel;

static uint8_t buttons_of(uint32_t word) {
    static const struct {
        uint32_t bit;
        uint8_t control;
    } map[] = {
        { 0x0100u, CONTROL_CENTER },
        { 0x0200u, CONTROL_NEXT },
        { 0x0400u, CONTROL_PREV },
        { 0x0800u, CONTROL_PLAY },
        { 0x1000u, CONTROL_MENU },
    };
    uint8_t buttons = 0u;
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); ++i) {
        if (word & map[i].bit) {
            buttons |= map[i].control;
        }
    }
    return buttons;
}

static bool decode(uint32_t word, AppleWheelState *state) {
    uint8_t position = (uint8_t)((word >> 16) & 0x7Fu);
    bool touched = (word & WORD_TOUCHED) != 0u;
    if ((word & WORD_FIXED_MASK) != WORD_STATE ||
        (touched && position >= APPLE_WHEEL_POSITIONS)) {
        return false;
    }
    state->buttons = buttons_of(word);
    state->touched = touched;
    state->confirmed = true;
    if (touched) {
        state->position = position;
    }
    return true;
}

static void let_go(void) {
    s_wheel.state.buttons = 0u;
    s_wheel.state.touched = false;
    s_wheel.state.confirmed = false;
}

static void suspect_loss(uint32_t now_ms) {
    s_wheel.state.confirmed = false;
    s_wheel.misaligned = true;
    s_wheel.bad_ms = now_ms;
    if (!s_wheel.in_doubt) {
        s_wheel.in_doubt = true;
        s_wheel.doubt_ms = now_ms;
    }
}

void AppleWheel_SetPower(bool on, uint32_t now_ms) {
    if (on == s_wheel.powered) {
        return;
    }
    if (on) {
        memset(&s_wheel, 0, sizeof(s_wheel));
        s_wheel.powered = true;
        s_wheel.powered_ms = now_ms;
        platform_gpio_write(PLATFORM_PIN_WHEEL_POWER, true);
        /* High: speak only when something changes. Low: a word every 0.7 ms. */
        platform_gpio_write(PLATFORM_PIN_WHEEL_CONFIG, true);
    } else {
        platform_wheel_stop();
        platform_gpio_write(PLATFORM_PIN_WHEEL_CONFIG, false);
        platform_gpio_write(PLATFORM_PIN_WHEEL_POWER, false);
        s_wheel.powered = false;
        s_wheel.listening = false;
        s_wheel.misaligned = false;
        s_wheel.in_doubt = false;
        let_go();
    }
}

bool AppleWheel_Update(uint32_t now_ms) {
    if (!s_wheel.powered) {
        return false;
    }
    if (!s_wheel.listening) {
        if (now_ms - s_wheel.powered_ms >= START_MS) {
            s_wheel.listening = platform_wheel_start();
        }
        return false;
    }

    uint32_t word = 0u;
    WheelLinkResult result = platform_wheel_read(&word);
    if (result == WHEEL_LINK_WORD) {
        if (decode(word, &s_wheel.state)) {
            s_wheel.last_ms = now_ms;
            s_wheel.misaligned = false;
            s_wheel.in_doubt = false;
        } else if (word != WORD_EMPTY && (word & WORD_FIXED_MASK) != WORD_OTHER) {
            /* A stray clock edge shifts every word after it. */
            suspect_loss(now_ms);
        }
        return true;
    }

    /* The first half may simply be in flight. A complete report on the next
     * poll confirms it. A half that persists past REALIGN_MS is truncated. */
    if (result == WHEEL_LINK_LOST || (result == WHEEL_LINK_PARTIAL && !s_wheel.misaligned)) {
        suspect_loss(now_ms);
    }
    if (s_wheel.misaligned && now_ms - s_wheel.bad_ms >= REALIGN_MS) {
        s_wheel.misaligned = false;
        platform_wheel_realign();
    }
    if (s_wheel.in_doubt && now_ms - s_wheel.doubt_ms >= DOUBT_MS) {
        s_wheel.in_doubt = false;
        let_go();
    }
    if (s_wheel.state.touched && now_ms - s_wheel.last_ms >= STILL_MS) {
        s_wheel.state.touched = false;
    }
    return false;
}

AppleWheelState AppleWheel_GetState(void) {
    return s_wheel.state;
}

bool AppleWheel_IsQuiet(void) {
    return !s_wheel.powered ||
           (s_wheel.listening && !s_wheel.misaligned && !s_wheel.in_doubt &&
            s_wheel.state.buttons == 0u && !s_wheel.state.touched);
}
