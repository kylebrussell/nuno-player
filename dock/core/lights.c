#include "lights.h"

#include <string.h>

/* Up and down once every `period`, 0..256, softer at both ends. */
static uint32_t breath(uint32_t ms, uint32_t period) {
    uint32_t x = ms % period * 512u / period;
    x = x < 256u ? x : 512u - x;
    return x * x * (768u - 2u * x) >> 16;
}

static Light dim(Light colour, uint32_t level) { /* 0..256 */
    return (Light){ (uint8_t)(colour.red * level >> 8), (uint8_t)(colour.green * level >> 8), (uint8_t)(colour.blue * level >> 8) };
}

static const Light WHITE = { 90, 80, 62 }, AMBER = { 120, 52, 0 }, GREEN = { 10, 110, 24 }, RED = { 130, 6, 0 };

static void draw_progress(const DockView *view, uint32_t ms, Light lights[LIGHTS]) {
    uint32_t filled = (uint32_t)view->permille * LIGHTS * 256u / 1000u;
    for (unsigned i = 0; i < LIGHTS; i++) {
        uint32_t level = filled > i * 256u ? filled - i * 256u : 0u;
        bool leading = level < 256u && (i == 0u || filled >= i * 256u);
        lights[i] = dim(WHITE, level < 256u ? level : 256u);
        if (leading) { /* always moving a little, so that it never looks stuck */
            uint32_t least = 24u + (breath(ms, 2400u) >> 2);
            lights[i] = dim(view->mood == MOOD_REPAIRING ? AMBER : WHITE, level > least ? level : least);
        }
    }
}

void Lights_Draw(const DockView *view, uint32_t now_ms, Light lights[LIGHTS]) {
    uint32_t ms = now_ms - view->since;
    memset(lights, 0, LIGHTS * sizeof(*lights));
    switch (view->mood) {
        case MOOD_RESTING:
            if (view->player) {
                lights[LIGHTS / 2u] = dim(WHITE, 16u);
            }
            break;
        case MOOD_LOADING: {
            uint32_t at = ms % 1600u;
            at = (at < 800u ? at : 1600u - at) * (LIGHTS - 1u) * 256u / 800u;
            for (unsigned i = 0; i < LIGHTS; i++) {
                uint32_t away = at > i * 256u ? at - i * 256u : i * 256u - at;
                lights[i] = dim(WHITE, away < 256u ? (256u - away) / 2u : 0u);
            }
            break;
        }
        case MOOD_NEEDS_PLAYER:
            lights[LIGHTS / 2u] = dim(WHITE, 12u + breath(ms, 2600u) * 3u / 4u);
            break;
        case MOOD_COPYING:
        case MOOD_REPAIRING:
            draw_progress(view, ms, lights);
            break;
        case MOOD_DONE: {
            uint32_t level = ms < 60000u ? 256u : ms < 64000u ? (64000u - ms) * 240u / 4000u + 16u : 16u;
            for (unsigned i = 0; i < LIGHTS; i++) {
                lights[i] = dim(GREEN, level);
            }
            break;
        }
        case MOOD_FAILED: {
            uint32_t at = ms % 2400u;
            bool on = at < 160u || (at >= 320u && at < 480u);
            for (unsigned i = 0; i < LIGHTS; i++) {
                lights[i] = dim(RED, on ? 256u : 20u);
            }
            break;
        }
    }
    if (view->weak_power && view->mood != MOOD_FAILED) {
        lights[0] = dim(AMBER, 90u);
    }
}
