#include "nuno/display_fb.h"

#include "nuno/display.h"
#include "ui_font.h"

#include <math.h>
#include <string.h>

static uint16_t s_frames[2][DISPLAY_FB_MAX_PIXELS];
static uint16_t s_kept[DISPLAY_FB_MAX_PIXELS];
static uint16_t *s_pixels = s_frames[0]; /* being drawn */
static const DeviceProfile *s_profile = NULL;
static const ThemePalette *s_theme = NULL;
static DisplayFbFlush s_flush = NULL;
static DisplayClip s_clip;
static int s_origin_x, s_origin_y;

/* --- Profile and geometry ------------------------------------------- */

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

bool Display_Init(const DeviceProfile *profile) {
    if (!profile ||
        (unsigned)(profile->screen.width * profile->screen.height) > DISPLAY_FB_MAX_PIXELS) {
        return false;
    }
    s_profile = profile;
    Display_Clear();
    return true;
}

/* --- Colour --------------------------------------------------------- */

static uint16_t rgb565(int r, int g, int b) {
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

/* `amount` of 256 parts of the colour. */
static uint16_t dimmed(uint16_t color, int amount) {
    unsigned r = ((color >> 11) * (unsigned)amount) >> 8;
    unsigned g = (((color >> 5) & 63u) * (unsigned)amount) >> 8;
    unsigned b = ((color & 31u) * (unsigned)amount) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static const ThemePalette *theme(void) {
    return s_theme ? s_theme : &Display_GetActiveProfile()->theme;
}

void Display_SetTheme(const ThemePalette *new_theme) {
    s_theme = new_theme;
}

static uint16_t role_color(uint8_t role) {
    const NunoColor *colors = theme()->colors;
    if (role == COLOR_ROLE_FAINT) {
        NunoColor a = colors[COLOR_ROLE_BACKGROUND], b = colors[COLOR_ROLE_FOREGROUND];
        return rgb565((3 * a.r + b.r) / 4, (3 * a.g + b.g) / 4, (3 * a.b + b.b) / 4);
    }
    if (role == COLOR_ROLE_BLACK) {
        return 0x0000u;
    }
    if (role == COLOR_ROLE_WHITE) {
        return 0xFFFFu;
    }
    NunoColor c = colors[(role < COLOR_ROLE_COUNT) ? role : COLOR_ROLE_FOREGROUND];
    return rgb565(c.r, c.g, c.b);
}

/* --- Frames --------------------------------------------------------- */

static size_t frame_bytes(void) {
    return (size_t)Display_GetWidth() * (size_t)Display_GetHeight() * sizeof(uint16_t);
}

void DisplayFb_SetFlush(DisplayFbFlush flush) {
    s_flush = flush;
}

const uint16_t *DisplayFb_GetPixels(void) {
    return (s_pixels == s_frames[0]) ? s_frames[1] : s_frames[0];
}

void Display_Update(void) {
    const uint16_t *finished = s_pixels;
    s_pixels = (s_pixels == s_frames[0]) ? s_frames[1] : s_frames[0];
    if (s_flush) {
        s_flush(finished);
    }
}

void Display_KeepFrame(void) {
    memcpy(s_kept, DisplayFb_GetPixels(), frame_bytes());
}

void Display_DrawKeptFrame(int x) {
    int width = Display_GetWidth();
    int left = (x > s_clip.left) ? x : s_clip.left;
    int right = (x + width < s_clip.right) ? x + width : s_clip.right;
    for (int y = s_clip.top; left < right && y < s_clip.bottom; ++y) {
        memcpy(&s_pixels[y * width + left], &s_kept[y * width + left - x],
               (size_t)(right - left) * sizeof(uint16_t));
    }
}

/* --- Rectangles ----------------------------------------------------- */

DisplayClip Display_Clip(int x, int y, int width, int height) {
    DisplayClip before = s_clip;
    x += s_origin_x;
    y += s_origin_y;
    if (x > s_clip.left) s_clip.left = x;
    if (y > s_clip.top) s_clip.top = y;
    if (x + width < s_clip.right) s_clip.right = x + width;
    if (y + height < s_clip.bottom) s_clip.bottom = y + height;
    return before;
}

void Display_Unclip(DisplayClip before) {
    s_clip = before;
}

void Display_SetOrigin(int x, int y) {
    s_origin_x = x;
    s_origin_y = y;
}

static void fill(int x, int y, int width, int height, uint16_t color) {
    int screen_width = Display_GetWidth();
    x += s_origin_x;
    y += s_origin_y;
    int right = (x + width < s_clip.right) ? x + width : s_clip.right;
    int bottom = (y + height < s_clip.bottom) ? y + height : s_clip.bottom;
    if (x < s_clip.left) x = s_clip.left;
    if (y < s_clip.top) y = s_clip.top;
    for (int row = y; row < bottom; ++row) {
        uint16_t *line = &s_pixels[row * screen_width];
        for (int column = x; column < right; ++column) {
            line[column] = color;
        }
    }
}

static void fill_gradient(int x, int y, int width, int height, NunoColor top, NunoColor bottom) {
    int span = (height > 1) ? height - 1 : 1;
    for (int row = 0; row < height; ++row) {
        fill(x, y + row, width, 1,
             rgb565(top.r + (bottom.r - top.r) * row / span,
                    top.g + (bottom.g - top.g) * row / span,
                    top.b + (bottom.b - top.b) * row / span));
    }
}

void Display_Clear(void) {
    s_clip = (DisplayClip){ 0, 0, Display_GetWidth(), Display_GetHeight() };
    Display_SetOrigin(0, 0);
    Display_FillRect(0, 0, Display_GetWidth(), Display_GetHeight(), COLOR_ROLE_BACKGROUND);
}

void Display_FillRect(int x, int y, int width, int height, uint8_t color) {
    fill(x, y, width, height, role_color(color));
}

void Display_DrawRect(int x, int y, int width, int height, uint8_t color) {
    int s = Display_GetMetrics()->fontScale;
    uint16_t ink = role_color(color);
    fill(x, y, width, s, ink);
    fill(x, y + height - s, width, s, ink);
    fill(x, y, s, height, ink);
    fill(x + width - s, y, s, height, ink);
}

void Display_FillRounded(int x, int y, int width, int height, int radius, uint8_t color) {
    static const uint8_t cuts[4][3] = { { 0, 0, 0 }, { 1, 0, 0 }, { 2, 1, 0 }, { 3, 1, 1 } };
    int s = Display_GetMetrics()->fontScale;
    uint16_t ink = role_color(color);
    for (int i = 0; i < radius; ++i) {
        int cut = cuts[radius][i] * s;
        fill(x + cut, y + i * s, width - 2 * cut, s, ink);
        fill(x + cut, y + height - (i + 1) * s, width - 2 * cut, s, ink);
    }
    fill(x, y + radius * s, width, height - 2 * radius * s, ink);
}

void Display_FillSelection(int x, int y, int width, int height) {
    const ThemePalette *colors = theme();
    if (colors->selectionGradient) {
        fill_gradient(x, y, width, height, colors->selectionGradTop, colors->selectionGradBottom);
    } else {
        Display_FillRect(x, y, width, height, COLOR_ROLE_SELECTED_BG);
    }
}

static uint8_t lighten(uint8_t value) {
    return (uint8_t)(value > 221 ? 255 : value + 34);
}

void Display_FillTitleBar(int x, int y, int width, int height) {
    const ThemePalette *colors = theme();
    if (colors->selectionGradient) {
        NunoColor base = colors->colors[COLOR_ROLE_TITLE_BG];
        NunoColor top = { lighten(base.r), lighten(base.g), lighten(base.b), 255 };
        fill_gradient(x, y, width, height, top, base);
    } else {
        Display_FillRect(x, y, width, height, COLOR_ROLE_TITLE_BG);
    }
}

/* --- Text ----------------------------------------------------------- */

static void fill_ink(void *context, int x, int y, int width, int height) {
    fill(x, y, width, height, *(const uint16_t *)context);
}

void Display_DrawLargeText(const char *text, int x, int y, int factor, uint8_t color) {
    uint16_t ink = role_color(color);
    UiFont_Draw(text, x, y, factor * Display_GetMetrics()->fontScale, fill_ink, &ink);
}

void Display_DrawText(const char *text, int x, int y, uint8_t color) {
    Display_DrawLargeText(text, x, y, 1, color);
}

int Display_MeasureText(const char *text) {
    return UiFont_Measure(text, Display_GetMetrics()->fontScale);
}

void Display_DrawShape(const char *shape, int x, int y, uint8_t color) {
    uint16_t ink = role_color(color);
    UiFont_DrawShape(shape, x, y, Display_GetMetrics()->fontScale, fill_ink, &ink);
}

/* --- Pictures ------------------------------------------------------- */

/* For albums without a cover: a note on grey, 16 by 16 blocks. */
#define PLAIN_BLOCKS 16
static const char *const kPlainCover[PLAIN_BLOCKS] = {
    "................", "................", "................", "......######....",
    "......######....", "......#....#....", "......#....#....", "......#....#....",
    "......#....#....", "......#....#....", "....###..###....", "...####.####....",
    "...####.####....", "....##...##.....", "................", "................",
};

/* Columns and rows count from 0 to 65535 across the picture. */
static uint16_t picture_pixel(const DisplayImage *image, unsigned column, unsigned row) {
    if (image) {
        unsigned size = (unsigned)image->size;
        return image->pixels[((row * size) >> 16) * size + ((column * size) >> 16)];
    }
    if (kPlainCover[row * PLAIN_BLOCKS >> 16][column * PLAIN_BLOCKS >> 16] == '#') {
        return rgb565(214, 218, 226);
    }
    int shade = 118 - (int)(row >> 10); /* from 118 down to 55 */
    return rgb565(shade, shade + 4, shade + 14);
}

void Display_DrawImage(const DisplayImage *image, int x, int y, int size) {
    int width = Display_GetWidth();
    x += s_origin_x;
    y += s_origin_y;
    unsigned step = 65536u / (unsigned)size;
    int left = (x > s_clip.left) ? x : s_clip.left;
    int right = (x + size < s_clip.right) ? x + size : s_clip.right;
    int bottom = (y + size < s_clip.bottom) ? y + size : s_clip.bottom;
    for (int row = (y > s_clip.top) ? y : s_clip.top; left < right && row < bottom; ++row) {
        uint16_t *line = &s_pixels[row * width];
        if (image && image->size == size) {
            memcpy(&line[left], &image->pixels[(row - y) * size + left - x],
                   (size_t)(right - left) * sizeof(uint16_t));
            continue;
        }
        for (int column = left; column < right; ++column) {
            line[column] = picture_pixel(image, (unsigned)(column - x) * step, (unsigned)(row - y) * step);
        }
    }
}

void Display_DrawCover(const DisplayImage *image, const DisplayCover *cover) {
    float width = cover->right - cover->left;
    int screen_width = Display_GetWidth();
    int first = (int)floorf(cover->left + 0.5f) + s_origin_x;
    int last = (int)floorf(cover->right + 0.5f) + s_origin_x;
    if (width < 1.0f) {
        return;
    }
    float tallest = (cover->left_height > cover->right_height) ? cover->left_height : cover->right_height;
    for (int column = (first > s_clip.left) ? first : s_clip.left; column < last && column < s_clip.right; ++column) {
        float t = ((float)(column - s_origin_x) + 0.5f - cover->left) / width;
        t = (t < 0.0f) ? 0.0f : (t > 0.999f) ? 0.999f : t;
        float height = cover->left_height + (cover->right_height - cover->left_height) * t;
        /* In perspective, the far half of a tilted cover looks narrower. */
        unsigned across = (unsigned)(65535.0f * t * cover->right_height / height);
        int rows = (int)(height + 0.5f);
        unsigned step = 65536u / (unsigned)rows;
        /* Seen from the middle of its height, so both far corners close in. */
        int foot = cover->floor + s_origin_y - (int)((tallest - height) * 0.5f + 0.5f);
        int top = foot - rows;
        uint16_t *out = &s_pixels[column];
        for (int y = (top > s_clip.top) ? top : s_clip.top; y < foot && y < s_clip.bottom; ++y) {
            out[y * screen_width] = dimmed(picture_pixel(image, across, (unsigned)(y - top) * step), cover->brightness);
        }
        for (int i = 0; i < cover->reflection && i < rows && foot + i < s_clip.bottom; ++i) {
            int light = cover->brightness * (cover->reflection - i) / (cover->reflection * 3);
            out[(foot + i) * screen_width] = dimmed(picture_pixel(image, across, (unsigned)(rows - 1 - i) * step), light);
        }
    }
}

void Display_FillFromImage(const DisplayImage *image) {
    unsigned r = 0u, g = 0u, b = 0u, count = 0u;
    for (int i = 0; i < image->size * image->size; i += 37) {
        uint16_t p = image->pixels[i];
        r += p >> 11;
        g += (p >> 5) & 63u;
        b += p & 31u;
        count++;
    }
    fill(0, 0, Display_GetWidth(), Display_GetHeight(),
         dimmed((uint16_t)(((r / count) << 11) | ((g / count) << 5) | (b / count)), 90));
}
