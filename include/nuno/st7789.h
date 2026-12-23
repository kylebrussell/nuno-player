#ifndef NUNO_ST7789_H
#define NUNO_ST7789_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * EastRising ER-TFT1.69-3: 240x280 IPS panel with an ST7789 controller, mounted
 * in landscape with its cable at the left as you look at the player.
 */
#define ST7789_WIDTH  280
#define ST7789_HEIGHT 240

typedef struct {
    void (*reset)(bool asserted);
    /* Send a command byte (DC low) and its parameters (DC high). */
    bool (*command)(uint8_t command, const uint8_t *params, size_t count);
    /* Stream RGB565 pixels (DC high), most significant byte first. */
    bool (*pixels)(const uint16_t *pixels, size_t count);
} ST7789_Bus;

/* Reset and configure. The panel shows whatever is in its RAM afterwards, so
 * flush a frame before turning the backlight on. */
bool ST7789_Init(const ST7789_Bus *bus);

/* Send one full ST7789_WIDTH x ST7789_HEIGHT frame. */
bool ST7789_Flush(const uint16_t *framebuffer);

/* Stop driving the glass between uses; RAM contents are kept. */
bool ST7789_Sleep(bool sleep);

#endif /* NUNO_ST7789_H */
