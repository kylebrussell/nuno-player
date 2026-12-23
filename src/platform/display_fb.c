#include "nuno/display_fb.h"

#include "nuno/display.h"
#include "font5x7.h"

#include <stddef.h>

static uint16_t s_pixels[DISPLAY_FB_MAX_WIDTH * DISPLAY_FB_MAX_HEIGHT];
static const DeviceProfile *s_profile = NULL;
static DisplayFbFlush s_flush = NULL;

/* --- Profile and geometry ------------------------------------------ */

const DeviceProfile *Display_GetActiveProfile(void) {
    return s_profile ? s_profile : NunoMini_GetProfile();
}

const UiMetrics *Display_GetMetrics(void) {
    return &Display_GetActiveProfile()->metrics;
}

int Display_GetWidth(void) {
    return Display_GetActiveProfile()->screen.width;
}

int Display_GetHeight(void) {
    return Display_GetActiveProfile()->screen.height;
}

int Display_MeasureText(const char *text) {
    return Font_MeasureText(text, Display_GetMetrics()->fontScale);
}

/* --- Colour --------------------------------------------------------- */

static uint16_t rgb565(int r, int g, int b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static uint16_t role_color(uint8_t role) {
    if (role >= COLOR_ROLE_COUNT) {
        role = COLOR_ROLE_FOREGROUND;
    }
    NunoColor c = Display_GetActiveProfile()->theme.colors[role];
    return rgb565(c.r, c.g, c.b);
}

/* --- Drawing -------------------------------------------------------- */

static void fill(int x, int y, int width, int height, uint16_t color) {
    int screen_width = Display_GetWidth();
    int right = x + width;
    int bottom = y + height;
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    if (right > screen_width) {
        right = screen_width;
    }
    if (bottom > Display_GetHeight()) {
        bottom = Display_GetHeight();
    }
    for (int row = y; row < bottom; ++row) {
        uint16_t *line = &s_pixels[row * screen_width];
        for (int column = x; column < right; ++column) {
            line[column] = color;
        }
    }
}

static void fill_gradient(int x, int y, int width, int height,
                          NunoColor top, NunoColor bottom) {
    int span = (height > 1) ? height - 1 : 1;
    for (int row = 0; row < height; ++row) {
        fill(x, y + row, width, 1,
             rgb565(top.r + (bottom.r - top.r) * row / span,
                    top.g + (bottom.g - top.g) * row / span,
                    top.b + (bottom.b - top.b) * row / span));
    }
}

bool Display_Init(const char *title, const DeviceProfile *profile) {
    (void)title;
    if (!profile || profile->screen.width > DISPLAY_FB_MAX_WIDTH ||
        profile->screen.height > DISPLAY_FB_MAX_HEIGHT) {
        return false;
    }
    s_profile = profile;
    Display_Clear();
    return true;
}

void DisplayFb_SetFlush(DisplayFbFlush flush) {
    s_flush = flush;
}

const uint16_t *DisplayFb_GetPixels(void) {
    return s_pixels;
}

void Display_Clear(void) {
    fill(0, 0, Display_GetWidth(), Display_GetHeight(), role_color(COLOR_ROLE_BACKGROUND));
}

void Display_Update(void) {
    if (s_flush) {
        (void)s_flush(s_pixels);
    }
}

void Display_DrawText(const char *text, int x, int y, uint8_t color) {
    if (!text) {
        return;
    }
    int scale = Display_GetMetrics()->fontScale;
    uint16_t ink = role_color(color);
    for (size_t i = 0; text[i] != '\0'; ++i) {
        const GlyphPattern *glyph = Font_FindGlyph(text[i]);
        for (int row = 0; glyph && row < 7; ++row) {
            for (int column = 0; column < 5; ++column) {
                if (glyph->rows[row][column] != ' ') {
                    fill(x + column * scale, y + row * scale, scale, scale, ink);
                }
            }
        }
        x += Font_GlyphAdvance(text[i], scale);
    }
}

void Display_FillRect(int x, int y, int width, int height, uint8_t color) {
    fill(x, y, width, height, role_color(color));
}

void Display_DrawRect(int x, int y, int width, int height, uint8_t color) {
    uint16_t ink = role_color(color);
    fill(x, y, width, 1, ink);
    fill(x, y + height - 1, width, 1, ink);
    fill(x, y, 1, height, ink);
    fill(x + width - 1, y, 1, height, ink);
}

void Display_FillSelection(int x, int y, int width, int height) {
    const ThemePalette *theme = &Display_GetActiveProfile()->theme;
    if (theme->selectionGradient) {
        fill_gradient(x, y, width, height,
                      theme->selectionGradTop, theme->selectionGradBottom);
    } else {
        Display_FillRect(x, y, width, height, COLOR_ROLE_SELECTED_BG);
    }
}

static uint8_t lighten(uint8_t value) {
    return (uint8_t)(value > 221 ? 255 : value + 34);
}

void Display_FillTitleBar(int x, int y, int width, int height) {
    const ThemePalette *theme = &Display_GetActiveProfile()->theme;
    if (theme->selectionGradient) {
        NunoColor base = theme->colors[COLOR_ROLE_TITLE_BG];
        NunoColor top = { lighten(base.r), lighten(base.g), lighten(base.b), 255 };
        fill_gradient(x, y, width, height, top, base);
    } else {
        Display_FillRect(x, y, width, height, COLOR_ROLE_TITLE_BG);
    }
}
