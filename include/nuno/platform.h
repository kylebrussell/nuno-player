#ifndef NUNO_PLATFORM_H
#define NUNO_PLATFORM_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

// I2C Interface
//
// Devices are addressed by their 7-bit address only. The platform layer knows
// which bus each one sits on (the DAC has its own 1.8 V bus on the nuno-mini
// board), so drivers never name a bus.
bool platform_i2c_init(void);
bool platform_i2c_write(uint8_t addr, const uint8_t* data, size_t len);
bool platform_i2c_read(uint8_t addr, uint8_t* data, size_t len);
// Write a 1- or 2-byte register address, then read with a repeated START.
bool platform_i2c_write_read(uint8_t addr,
                             const uint8_t* reg, size_t reg_len,
                             uint8_t* data, size_t len);

// GPIO Interface
//
// `pin` is one of these board signals, not an MCU pin number. `state` is the
// electrical level, so a signal ending in _N is asserted by writing false.
typedef enum {
    PLATFORM_PIN_EN_1V8 = 0,     // out: 1.8 V rails (DAC and its MCU bank)
    PLATFORM_PIN_EN_4V,          // out: display backlight rail
    PLATFORM_PIN_DAC_RESET_N,    // out
    PLATFORM_PIN_WHEEL_POWER,    // out: Click Wheel load switch
    PLATFORM_PIN_WHEEL_CONFIG,   // out: high = the wheel only reports changes
    PLATFORM_PIN_SD_POWER,       // out: microSD load switch
    PLATFORM_PIN_SD_DETECT_N,    // in: low = card present
    PLATFORM_PIN_USB_POWER_N,    // in: low = charger sees a good 5 V input
    PLATFORM_PIN_BATTERY_LOW_N,  // in: low = fuel gauge alert
    PLATFORM_PIN_HOLD_N,         // in: low = hold switch on
    PLATFORM_PIN_COUNT
} PlatformPin;

bool platform_gpio_init(void);
void platform_gpio_write(uint8_t pin, bool state);
bool platform_gpio_read(uint8_t pin);

// Click Wheel link
//
// The wheel supplies the clock and sends 32-bit words when it likes, least
// significant bit first. The platform only listens, also during deep sleep.
typedef enum {
    WHEEL_LINK_EMPTY,
    WHEEL_LINK_WORD,
    WHEEL_LINK_PARTIAL, // one 16-bit frame waiting for its partner
    WHEEL_LINK_LOST,    // overrun in the receiver or its software queue
} WheelLinkResult;

bool platform_wheel_start(void);
void platform_wheel_stop(void);
WheelLinkResult platform_wheel_read(uint32_t *word);
void platform_wheel_realign(void);        // start the next word from its first bit

// Time Interface
void platform_delay_ms(uint32_t ms);
uint32_t platform_get_time_ms(void);

#endif // NUNO_PLATFORM_H
