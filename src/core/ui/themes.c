#include "themes.h"

#include "nuno/display.h"

#define RGB(r, g, b) { (r), (g), (b), 255 }

/* The iPod mini's screen with its backlight on: no title bar to speak of, just a
 * line under the title, and an inverted bar for the chosen row. */
static const ThemePalette kClassic = {
    .colors = {
        [COLOR_ROLE_BACKGROUND]  = RGB(190, 208, 226),
        [COLOR_ROLE_FOREGROUND]  = RGB(26, 32, 62),
        [COLOR_ROLE_SELECTED_BG] = RGB(26, 32, 62),
        [COLOR_ROLE_SELECTED_FG] = RGB(206, 221, 236),
        [COLOR_ROLE_TITLE_BG]    = RGB(190, 208, 226),
        [COLOR_ROLE_TITLE_FG]    = RGB(26, 32, 62),
        [COLOR_ROLE_ACCENT]      = RGB(26, 32, 62),
    },
};

static const ThemePalette kDark = {
    .colors = {
        [COLOR_ROLE_BACKGROUND]  = RGB(12, 13, 16),
        [COLOR_ROLE_FOREGROUND]  = RGB(232, 234, 240),
        [COLOR_ROLE_SELECTED_BG] = RGB(58, 104, 190),
        [COLOR_ROLE_SELECTED_FG] = RGB(255, 255, 255),
        [COLOR_ROLE_TITLE_BG]    = RGB(34, 36, 43),
        [COLOR_ROLE_TITLE_FG]    = RGB(232, 234, 240),
        [COLOR_ROLE_ACCENT]      = RGB(96, 148, 240),
    },
    .selectionGradient = true,
    .selectionGradTop = RGB(86, 138, 226),
    .selectionGradBottom = RGB(36, 78, 164),
};

const ThemePalette *Themes_Get(ColorChoice choice) {
    if (Display_GetActiveProfile()->screen.colorModel != DISPLAY_COLOR_RGB) {
        return NULL;
    }
    return (choice == COLORS_CLASSIC) ? &kClassic : (choice == COLORS_DARK) ? &kDark : NULL;
}
