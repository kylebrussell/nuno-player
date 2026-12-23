#ifndef NUNO_DISPLAY_FB_H
#define NUNO_DISPLAY_FB_H

#include <stdbool.h>
#include <stdint.h>

/* Where finished frames go. See nuno/display.h for the drawing. */

/* The largest screen the static framebuffers hold. */
#ifndef DISPLAY_FB_MAX_PIXELS
#define DISPLAY_FB_MAX_PIXELS (280u * 240u)
#endif

/* Called by Display_Update(). There are two framebuffers in turn: this one stays
 * as it is until the call after next, so sending it may still be going on when
 * the function returns, but must be over before the next call returns. */
typedef void (*DisplayFbFlush)(const uint16_t *pixels);
void DisplayFb_SetFlush(DisplayFbFlush flush);

/* The frame last shown: row-major, no padding, Display_GetWidth() wide. */
const uint16_t *DisplayFb_GetPixels(void);

#endif /* NUNO_DISPLAY_FB_H */
