#ifndef NUNO_SIM_WINDOW_H
#define NUNO_SIM_WINDOW_H

#include "nuno/device_profile.h"

#include <stdbool.h>
#include <stdint.h>

/*
 * The simulator's window: a device's case and wheel around the picture that
 * Display_*() has drawn, see nuno/display_fb.h.
 */

/* Also makes the profile the active one. Again for another device. */
bool SimWindow_Open(const DeviceProfile *profile);
void SimWindow_Close(void);

/* Draw everything and show it. `active_button` lights up on the wheel. */
void SimWindow_Show(uint8_t active_button);
/* What the window shows, as a BMP file. */
bool SimWindow_SaveScreenshot(const char *path);

#endif /* NUNO_SIM_WINDOW_H */
