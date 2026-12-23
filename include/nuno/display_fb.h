#ifndef NUNO_DISPLAY_FB_H
#define NUNO_DISPLAY_FB_H

#include <stdbool.h>
#include <stdint.h>

/*
 * Display_* for real hardware: draws into an RGB565 framebuffer and hands each
 * finished frame to a panel driver.
 */

/* Largest screen the static framebuffer holds. */
#define DISPLAY_FB_MAX_WIDTH  280
#define DISPLAY_FB_MAX_HEIGHT 240

/* Called by Display_Update(). Must return only once the frame has been sent,
 * because drawing the next one reuses the same memory. */
typedef bool (*DisplayFbFlush)(const uint16_t *pixels);
void DisplayFb_SetFlush(DisplayFbFlush flush);

/* Row-major, no padding, width = Display_GetWidth(). */
const uint16_t *DisplayFb_GetPixels(void);

#endif /* NUNO_DISPLAY_FB_H */
