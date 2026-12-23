#include "nuno/st7789.h"

#include "nuno/platform.h"

#define CMD_SLPIN   0x10u
#define CMD_SLPOUT  0x11u
#define CMD_NORON   0x13u
#define CMD_INVON   0x21u
#define CMD_DISPOFF 0x28u
#define CMD_DISPON  0x29u
#define CMD_CASET   0x2Au
#define CMD_RASET   0x2Bu
#define CMD_RAMWR   0x2Cu
#define CMD_TEON    0x35u
#define CMD_MADCTL  0x36u
#define CMD_COLMOD  0x3Au

/* Landscape, cable at the left: mirror rows and swap axes. If the picture is
 * upside down on real glass, 0x60 turns it round and the offset still holds. */
#define MADCTL_LANDSCAPE 0xA0u

/* The 280-pixel axis sits in the middle of the controller's 320 lines. */
#define COLUMN_OFFSET ((320 - ST7789_WIDTH) / 2)

static const ST7789_Bus *s_bus = NULL;

static bool set_range(uint8_t command, uint16_t first, uint16_t last) {
    const uint8_t params[4] = {
        (uint8_t)(first >> 8), (uint8_t)first, (uint8_t)(last >> 8), (uint8_t)last
    };
    return s_bus->command(command, params, sizeof(params));
}

bool ST7789_Init(const ST7789_Bus *bus) {
    if (!bus || !bus->reset || !bus->command || !bus->pixels) {
        return false;
    }
    s_bus = bus;

    s_bus->reset(true);
    platform_delay_ms(1u);
    s_bus->reset(false);
    platform_delay_ms(120u);

    /* Contrast and gamma stay at the controller's defaults. */
    static const uint8_t rgb565 = 0x55u;
    static const uint8_t landscape = MADCTL_LANDSCAPE;
    static const uint8_t tear_vblank = 0x00u;

    if (!s_bus->command(CMD_SLPOUT, NULL, 0u)) {
        return false;
    }
    platform_delay_ms(120u);

    return s_bus->command(CMD_COLMOD, &rgb565, 1u) &&
           s_bus->command(CMD_MADCTL, &landscape, 1u) &&
           s_bus->command(CMD_INVON, NULL, 0u) && /* IPS glass is inverted */
           s_bus->command(CMD_NORON, NULL, 0u) &&
           s_bus->command(CMD_TEON, &tear_vblank, 1u) &&
           set_range(CMD_CASET, COLUMN_OFFSET, COLUMN_OFFSET + ST7789_WIDTH - 1) &&
           set_range(CMD_RASET, 0u, ST7789_HEIGHT - 1) &&
           s_bus->command(CMD_DISPON, NULL, 0u);
}

bool ST7789_Flush(const uint16_t *framebuffer) {
    if (!s_bus || !framebuffer) {
        return false;
    }
    return s_bus->command(CMD_RAMWR, NULL, 0u) &&
           s_bus->pixels(framebuffer, (size_t)ST7789_WIDTH * ST7789_HEIGHT);
}

bool ST7789_Sleep(bool sleep) {
    if (!s_bus) {
        return false;
    }
    if (sleep) {
        return s_bus->command(CMD_DISPOFF, NULL, 0u) &&
               s_bus->command(CMD_SLPIN, NULL, 0u);
    }
    if (!s_bus->command(CMD_SLPOUT, NULL, 0u)) {
        return false;
    }
    platform_delay_ms(120u);
    return s_bus->command(CMD_DISPON, NULL, 0u);
}
