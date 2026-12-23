#ifndef NUNO_UI_DRAW_H
#define NUNO_UI_DRAW_H

#include "ui_state.h"

#include "nuno/display.h"
#include "nuno/rip_status.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * What the views have in common. Sizes in here called "units" are pixels of the
 * original iPod mini's screen, drawn as fontScale pixels each.
 */

/* Set by a view that has not come to rest, so that it is drawn again soon. */
extern bool ui_moving;

int ui_scale(void);
/* The lowest row that may be used this far from the side of the screen, which
 * may have round corners and rows hidden by the case. */
int ui_bottom(int from_side);

/* Move `value` towards `target`, quickly at first. `ms` is how much time has
 * passed, and `time` how long most of the way takes. */
float ui_ease(float value, float target, float ms, float time);

typedef enum { ALIGN_LEFT, ALIGN_CENTER, ALIGN_RIGHT } Align;

/* Text that is too long ends in "...". */
void ui_text(const char *text, int x, int y, int width, Align align, uint8_t color);
/* Text that is too long moves past, after a moment. `since` is when it appeared. */
void ui_running_text(const char *text, int x, int y, int width, Align align, uint8_t color,
                     uint32_t now, uint32_t since);
/* Minutes and seconds, or hours too. */
void ui_time(char *out, size_t size, uint32_t seconds);

/* A bar filled up to `value` of `highest`. */
#define UI_BAR_UNITS 7
void ui_bar(int x, int y, int width, int value, int highest);
/* A diamond on such a bar. */
void ui_marker(int x, int y, int width, int value, int highest);

/* The views, below the title bar. */
void NowPlaying_Draw(const UIState *state, uint32_t now);
void CoverFlow_Draw(const UIState *state, uint32_t now, float ms, bool fresh);
void RipView_Draw(const RipStatus *rip, uint32_t now);
const char *RipView_Title(const RipStatus *rip);

#endif /* NUNO_UI_DRAW_H */
