#ifndef NUNO_DISPLAY_H
#define NUNO_DISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nuno/device_profile.h"

/*
 * Drawing for the menus. Everything goes into an RGB565 framebuffer in memory
 * (display_fb.c), which the device sends to its panel and the simulator shows in
 * a window, so both show exactly the same pixels.
 *
 * Geometry, layout metrics and colours come from the active DeviceProfile.
 * Colours are passed as a ColorRole.
 */

/* --- Active profile ------------------------------------------------- */

/* False if the profile's screen is too big for the framebuffer. */
bool Display_Init(const DeviceProfile *profile);
const DeviceProfile *Display_GetActiveProfile(void); /* never NULL */
const UiMetrics *Display_GetMetrics(void);
int Display_GetWidth(void);
int Display_GetHeight(void);

/* Colours to use in place of the profile's own; NULL goes back to those. */
void Display_SetTheme(const ThemePalette *theme);

#define DISPLAY_WIDTH  (Display_GetWidth())
#define DISPLAY_HEIGHT (Display_GetHeight())

/* --- Frames --------------------------------------------------------- */

void Display_Clear(void);
/* Show what has been drawn. What the framebuffer holds afterwards is undefined,
 * so each frame has to be drawn completely. */
void Display_Update(void);

/* Keep a copy of the frame last shown, and draw it moved sideways, for one
 * screen to slide out as the next slides in. */
void Display_KeepFrame(void);
void Display_DrawKeptFrame(int x);

/* --- Drawing -------------------------------------------------------- */

/* Moves everything that is drawn or clipped after it. Display_Clear() resets it. */
void Display_SetOrigin(int x, int y);

/* Keep to this part of what could be drawn on before, and later go back to that. */
typedef struct {
    int left, top, right, bottom;
} DisplayClip;
DisplayClip Display_Clip(int x, int y, int width, int height);
void Display_Unclip(DisplayClip before);

void Display_FillRect(int x, int y, int width, int height, uint8_t color);
void Display_DrawRect(int x, int y, int width, int height, uint8_t color);
/* Corners cut by `radius` font pixels, up to 3. */
void Display_FillRounded(int x, int y, int width, int height, int radius, uint8_t color);

/* The highlight behind the chosen row, and the title bar. Themes with a gradient
 * have them shaded. */
void Display_FillSelection(int x, int y, int width, int height);
void Display_FillTitleBar(int x, int y, int width, int height);

/* UTF-8. `y` is the top of the capital letters. */
void Display_DrawText(const char *text, int x, int y, uint8_t color);
/* Larger than the profile's text by a whole factor. */
void Display_DrawLargeText(const char *text, int x, int y, int factor, uint8_t color);
int Display_MeasureText(const char *text);
/* A symbol, as rows of '#' and '.' separated by '/'. */
void Display_DrawShape(const char *shape, int x, int y, uint8_t color);

/* --- Pictures ------------------------------------------------------- */

typedef struct {
    const uint16_t *pixels; /* RGB565, square, without padding */
    int size;
} DisplayImage;

/* An album cover without one of its own gets a plain picture: pass NULL. */
void Display_DrawImage(const DisplayImage *image, int x, int y, int size);

/* A cover standing at an angle, with its reflection on the floor below. */
typedef struct {
    float left;          /* of the whole cover, in screen pixels */
    float right;
    float left_height;   /* the nearer edge is the taller one */
    float right_height;
    int floor;           /* where the taller edge stands */
    int reflection;      /* rows of it to draw */
    int brightness;      /* 0 to 256 */
} DisplayCover;

void Display_DrawCover(const DisplayImage *image, const DisplayCover *cover);

/* Fill the screen with a dark shade of the picture's average colour. */
void Display_FillFromImage(const DisplayImage *image);

#endif /* NUNO_DISPLAY_H */
