#include "nuno/device_profile.h"

/*
 * The NUNO board in an iPod mini shell. Positions come from the PCB layout
 * (hardware/gen/place.py), at the panel's own 280 px / 32.63 mm.
 */
#define PX(mm) ((int)((mm) * 280.0f / 32.63f + 0.5f))
#define RGB(r, g, b) { (r), (g), (b), 255 }

/* Where the board's own coordinates start in the 51.2 x 91.5 mm shell. */
#define BOARD_X 3.6f
#define BOARD_Y 2.5f

static const DeviceProfile kNunoMini = {
    .id = "nuno-mini",
    .displayName = "NUNO mini",
    .year = 2026,
    .screen = {
        .width = 280,
        .height = 240,
        .colorModel = DISPLAY_COLOR_RGB,
        .cornerRadius = 43,
        .originX = PX(BOARD_X + 5.685f),
        .originY = PX(BOARD_Y + 2.765f),
    },
    /* The shell's window is a little shorter than the picture: it hides 7 rows
     * at the top and bottom, 10 if the board sits slightly off centre (see
     * hardware/gen/check_fit.py). That leaves 220 rows, exactly twice the iPod
     * mini's 110, and 280 columns to twice its 138. So its layout fits pixel for
     * pixel at 2x, at almost the same size in millimetres: a title and five rows.
     * The margin includes the two spare columns, and clears the round corners. */
    .metrics = {
        .edgeInset = 10,
        .titleBarHeight = 10 + 2 * 20,
        .itemHeight = 2 * 18,
        .textHeight = 2 * 8,
        .textMargin = 2 + 2 * 6,
        .fontScale = 2,
    },
    .wheel = {
        .type = WHEEL_CLICK,
        .centerX = PX(BOARD_X + 22.0f),
        .centerY = PX(BOARD_Y + 60.3f),
        .outerRadius = PX(17.0f),
        .innerRadius = PX(6.2f),
        .ringLight = RGB(216, 218, 222),
        .ringDark = RGB(174, 177, 184),
        .hubColor = RGB(226, 228, 232),
        .labelColor = RGB(70, 73, 82),
    },
    .chassis = {
        .canvasWidth = PX(51.2f),
        .canvasHeight = PX(91.5f),
        .windowScale = 1,
        .bodyTop = RGB(228, 230, 234),
        .bodyBottom = RGB(182, 186, 193),
        .bezelColor = RGB(24, 25, 30),
        .material = MATERIAL_ALUMINIUM,
        .cornerRadius = 40,
        .bodyInset = 10,
        .backdropTop = RGB(214, 216, 220),
        .backdropBottom = RGB(176, 178, 184),
    },
    .theme = {
        .colors = {
            [COLOR_ROLE_BACKGROUND]  = RGB(246, 247, 249),
            [COLOR_ROLE_FOREGROUND]  = RGB(22, 24, 28),
            [COLOR_ROLE_SELECTED_BG] = RGB(74, 124, 214),
            [COLOR_ROLE_SELECTED_FG] = RGB(255, 255, 255),
            [COLOR_ROLE_TITLE_BG]    = RGB(226, 229, 234),
            [COLOR_ROLE_TITLE_FG]    = RGB(24, 26, 30),
            [COLOR_ROLE_ACCENT]      = RGB(60, 110, 205),
        },
        .selectionGradient = true,
        .selectionGradTop = RGB(126, 170, 236),
        .selectionGradBottom = RGB(52, 104, 198),
    },
};

const DeviceProfile *NunoMini_GetProfile(void) {
    return &kNunoMini;
}
