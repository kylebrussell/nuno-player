#ifndef NUNO_UI_FONT_H
#define NUNO_UI_FONT_H

/*
 * Drawing UTF-8 text in the mini font (font_mini.h), whatever it is drawn on. A
 * character the font lacks becomes a question mark.
 */

#define UI_FONT_HEIGHT 8 /* of the capitals, in font pixels */

/* Fill a rectangle with the text's colour. */
typedef void (*UiFontFill)(void *context, int x, int y, int width, int height);

/* Width in pixels when each font pixel is `scale` screen pixels wide. */
int UiFont_Measure(const char *text, int scale);

/* `y` is the top of the capital letters. Accents reach above it, and letters
 * such as g and p below the line. */
void UiFont_Draw(const char *text, int x, int y, int scale, UiFontFill fill, void *context);

/* A symbol made of rows like those in font_mini.h. */
void UiFont_DrawShape(const char *shape, int x, int y, int scale, UiFontFill fill, void *context);

#endif /* NUNO_UI_FONT_H */
