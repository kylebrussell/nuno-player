#ifndef DOCK_LIGHTS_H
#define DOCK_LIGHTS_H

#include <stdbool.h>
#include <stdint.h>

/* Five lights in the front edge of the dock. No text, so few and plain signs. */

#define LIGHTS 5u

typedef enum {
    MOOD_RESTING,      /* dark; a faint light if a player is charging */
    MOOD_LOADING,      /* a disc is going in, or the player is coming up: a light runs along */
    MOOD_NEEDS_PLAYER, /* a disc but no player: the middle one breathes */
    MOOD_COPYING,      /* they fill up from the left */
    MOOD_REPAIRING,    /* the same, with the leading one amber */
    MOOD_DONE,         /* all green, then fading away */
    MOOD_FAILED,       /* two red blinks, again and again */
} DockMood;

typedef struct {
    DockMood mood;
    uint16_t permille;
    bool player;       /* one is in the cradle */
    bool weak_power;   /* the charger gives too little: the first light glows amber */
    uint32_t since;    /* when this mood began, in ms */
} DockView;

typedef struct { uint8_t red, green, blue; } Light;

void Lights_Draw(const DockView *view, uint32_t now_ms, Light lights[LIGHTS]);

#endif /* DOCK_LIGHTS_H */
