#include "ui_font.h"

#include "font_mini.h"
#include "nuno/latin.h"

#include <stdbool.h>
#include <string.h>

#define LETTER_GAP 1 /* font pixels */

static int shape_width(const char *shape) {
    int widest = 0, width = 0;
    for (; *shape; ++shape) {
        width = (*shape == '/') ? 0 : width + 1;
        if (width > widest) {
            widest = width;
        }
    }
    return widest;
}

static int shape_rows(const char *shape) {
    int rows = 1;
    for (; *shape; ++shape) {
        rows += (*shape == '/');
    }
    return rows;
}

void UiFont_DrawShape(const char *shape, int x, int y, int scale, UiFontFill fill, void *context) {
    int column = 0;
    while (*shape) {
        int run = 0;
        while (shape[run] == '#') {
            run++;
        }
        if (run > 0) {
            fill(context, x + column * scale, y, run * scale, scale);
            shape += run;
            column += run;
        } else {
            if (*shape == '/') {
                y += scale;
                column = -1;
            }
            shape++;
            column++;
        }
    }
}

typedef struct {
    const char *shape;
    int x;
    const char *accent; /* NULL if none */
    int accent_x;
    int accent_y;
    int width;
} Letter;

static bool find_letter(uint32_t character, Letter *letter) {
    memset(letter, 0, sizeof(*letter));
    letter->shape = FontMini_Shape(character);
    if (letter->shape) {
        letter->width = shape_width(letter->shape);
        return true;
    }

    LatinAccent accent;
    uint32_t plain = Latin_Split(character, &accent);
    if (accent == LATIN_NO_ACCENT) {
        return false;
    }
    bool above = accent < LATIN_CEDILLA;
    if (above && plain == 'i') {
        plain = 0x0131u; /* without its dot */
    } else if (above && plain == 'j') {
        plain = 0x0237u;
    }
    letter->shape = FontMini_Shape(plain);
    letter->accent = FontMini_AccentShape(accent);
    int width = shape_width(letter->shape);
    int accent_width = shape_width(letter->accent);

    if (accent == LATIN_APOSTROPHE) {
        letter->accent_x = width + 1;
        letter->width = letter->accent_x + accent_width;
        return true;
    }
    /* Centred on each other. A wide accent needs room beside a narrow letter. */
    letter->width = (accent_width > width) ? accent_width : width;
    letter->x = (letter->width - width) / 2;
    letter->accent_x = (letter->width - accent_width) / 2;
    if (above) {
        int top = (letter->shape[0] == '/') ? 2 : 0; /* small letters start lower */
        letter->accent_y = top - 1 - shape_rows(letter->accent);
    } else {
        letter->accent_y = UI_FONT_HEIGHT;
        if (accent == LATIN_OGONEK) {
            letter->accent_x = letter->width - accent_width;
        }
    }
    return true;
}

static int draw_text(const char *text, int x, int y, int scale, UiFontFill fill, void *context) {
    uint32_t character;
    while (text && (character = Latin_Next(&text)) != 0u) {
        Letter letter;
        const char *plain = Latin_Plain(character);
        if (plain) {
            x = draw_text(plain, x, y, scale, fill, context);
            continue;
        }
        if (!find_letter(character, &letter)) {
            (void)find_letter('?', &letter);
        }
        if (fill) {
            UiFont_DrawShape(letter.shape, x + letter.x * scale, y, scale, fill, context);
            if (letter.accent) {
                UiFont_DrawShape(letter.accent, x + letter.accent_x * scale,
                                 y + letter.accent_y * scale, scale, fill, context);
            }
        }
        x += (letter.width + LETTER_GAP) * scale;
    }
    return x;
}

void UiFont_Draw(const char *text, int x, int y, int scale, UiFontFill fill, void *context) {
    (void)draw_text(text, x, y, scale, fill, context);
}

int UiFont_Measure(const char *text, int scale) {
    int width = draw_text(text, 0, 0, scale, NULL, NULL);
    return (width > 0) ? width - LETTER_GAP * scale : 0;
}
