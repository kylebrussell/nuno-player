#ifndef NUNO_THEMES_H
#define NUNO_THEMES_H

#include "nuno/device_profile.h"
#include "nuno/settings.h"

/* The colours of one choice, or NULL for the device's own. Screens without
 * colour always keep those. */
const ThemePalette *Themes_Get(ColorChoice choice);

#endif /* NUNO_THEMES_H */
