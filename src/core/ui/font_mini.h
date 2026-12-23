#ifndef NUNO_FONT_MINI_H
#define NUNO_FONT_MINI_H

#include <stdint.h>

#include "nuno/latin.h"

/*
 * Letter shapes in the style of the iPod mini's screen. Use ui_font.h to draw
 * text; it combines these letters and accents.
 *
 * A shape is its rows from the top of the capitals down, separated by '/', with
 * '#' for ink.
 */

/* NULL if the font has no such character. */
const char *FontMini_Shape(uint32_t character);
const char *FontMini_AccentShape(LatinAccent accent);

#endif /* NUNO_FONT_MINI_H */
