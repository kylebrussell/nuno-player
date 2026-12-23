#ifndef NUNO_FONT5X7_H
#define NUNO_FONT5X7_H

/*
 * The UI's 5x7 bitmap font, shared by the simulator and the device's
 * framebuffer renderer so that both lay text out identically.
 */
typedef struct {
    char ch;
    const char *rows[7]; /* five characters each, ' ' = off */
} GlyphPattern;

/* NULL when the font has no such character. Lower case maps to upper. */
const GlyphPattern *Font_FindGlyph(char c);

/* Horizontal advance in pixels at an integer magnification. */
int Font_GlyphAdvance(char c, int scale);

int Font_MeasureText(const char *text, int scale);

#endif /* NUNO_FONT5X7_H */
