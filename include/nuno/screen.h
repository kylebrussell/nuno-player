#ifndef NUNO_SCREEN_H
#define NUNO_SCREEN_H

#include <stdbool.h>
#include <stdint.h>

/* The display panel, its SPI link and its backlight. */

/* Bring the panel up with the backlight off, and connect it to Display_*. */
bool Screen_Init(void);

/* Wake or sleep the panel and its backlight supply. Waking leaves the backlight
 * off, so a fresh frame can be drawn first. */
void Screen_SetPower(bool on);

/* 0..100 % */
void Screen_SetBacklight(uint8_t percent);

/* Frames are sent in the background. Wait until the last one has arrived. */
void Screen_Finish(void);

#endif /* NUNO_SCREEN_H */
