#include "nuno/iqs7222a.h"

#include "nuno/platform.h"

#include <stddef.h>

#define REG_STATUS        0x10u    /* then events, proximity, touch */
#define REG_COUNTS_CH1    0x21u
#define REG_LTA_CH1       0x31u
#define REG_CONTROL       0xD0u
#define REG_REPORT_RATE   0xD4u
#define REG_EVENT_MASK    0xDAu
#define REG_I2C_SETTINGS  0xDCu
#define END_WINDOW        0xFFu

#define STATUS_RESET      0x0008u
#define STATUS_ATI_ERROR  0x0002u
#define TOUCH_CH1_TO_CH4  0x001Eu

/* Reserved bits 2 and 3 read as 1 at reset and are kept. Bit 0 stops an I2C STOP
 * from ending the window, so several transfers fit in one. */
#define I2C_KEEP_WINDOW   0x000Du

/* Stream while touched, automatic power modes, run self-tuning, clear reset. */
#define CONTROL_RUN       0x00B5u

/* Wheel feel. Expect to tune the threshold once the real cap is fitted: it is
 * a fraction of the resting signal in 1/256ths. */
#define TOUCH_THRESHOLD   16u
#define TOUCH_HYSTERESIS  64u
#define REPORT_PERIOD_MS  10u

#define WINDOW_TIMEOUT_MS 200u

typedef struct {
    uint16_t reg;
    uint16_t value;
} RegValue;

/*
 * Electrodes 0..3 are W, N, S, E on the board. Channel 0 senses all four at once
 * and wakes the chip from its lowest power mode; channels 1..4 read one each.
 * Channels 5..9 and the Hall sensor have nothing connected and are turned off.
 */
static const RegValue kSetup[] = {
    { 0x8001u, 0x07E1u },  /* cycle 0: self-capacitance on electrodes 0-3 */
    { 0x8101u, 0x00E1u },  /* cycles 1-4: one electrode each */
    { 0x8201u, 0x0161u },
    { 0x8301u, 0x0261u },
    { 0x8401u, 0x0461u },
    { 0xA000u, 0x11FBu },  /* channel 0: all four, 80 pF sampling cap */
    { 0xA100u, 0x191Bu },  /* channels 1-4: one each, references held together */
    { 0xA200u, 0x192Bu },
    { 0xA300u, 0x194Bu },
    { 0xA400u, 0x198Bu },
    { 0xA500u, 0x10F3u },  /* channels 5-11 off */
    { 0xA600u, 0x1013u },
    { 0xA700u, 0x1023u },
    { 0xA800u, 0x1043u },
    { 0xA900u, 0x1083u },
    { 0xAA00u, 0x1003u },
    { 0xAB00u, 0x1003u },
    { 0x9101u, (TOUCH_HYSTERESIS << 8) | TOUCH_THRESHOLD },
    { 0x9201u, (TOUCH_HYSTERESIS << 8) | TOUCH_THRESHOLD },
    { 0x9301u, (TOUCH_HYSTERESIS << 8) | TOUCH_THRESHOLD },
    { 0x9401u, (TOUCH_HYSTERESIS << 8) | TOUCH_THRESHOLD },
    { 0xC000u, 0x0000u },  /* touch output pin is not connected */
    { REG_REPORT_RATE, REPORT_PERIOD_MS },
    { REG_EVENT_MASK, 0x1002u },  /* touch and self-tuning events */
    { REG_CONTROL, CONTROL_RUN }, /* last: starts the chip on these settings */
};

/* Addresses above 0xFF go out big-endian as two bytes, the rest as one. Data is
 * always little-endian. */
static bool write_reg(uint16_t reg, uint16_t value) {
    uint8_t frame[4];
    size_t length = 0;
    if (reg > 0xFFu) {
        frame[length++] = (uint8_t)(reg >> 8);
    }
    frame[length++] = (uint8_t)reg;
    frame[length++] = (uint8_t)value;
    frame[length++] = (uint8_t)(value >> 8);
    return platform_i2c_write(IQS7222A_I2C_ADDR, frame, length);
}

static bool read_words(uint8_t reg, uint16_t *words, size_t count) {
    uint8_t raw[8];
    if (count * 2u > sizeof(raw) ||
        !platform_i2c_write_read(IQS7222A_I2C_ADDR, &reg, 1u, raw, count * 2u)) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        words[i] = (uint16_t)(raw[2u * i] | ((uint16_t)raw[2u * i + 1u] << 8));
    }
    return true;
}

static bool end_window(void) {
    const uint8_t command = END_WINDOW;
    return platform_i2c_write(IQS7222A_I2C_ADDR, &command, 1u);
}

static bool wait_for_window(void) {
    for (uint32_t waited = 0; waited < WINDOW_TIMEOUT_MS; ++waited) {
        if (IQS7222A_Ready()) {
            return true;
        }
        platform_delay_ms(1u);
    }
    return false;
}

bool IQS7222A_Ready(void) {
    return !platform_gpio_read(PLATFORM_PIN_WHEEL_READY_N);
}

bool IQS7222A_Init(void) {
    platform_gpio_write(PLATFORM_PIN_WHEEL_RESET_N, false);
    platform_delay_ms(2u);
    platform_gpio_write(PLATFORM_PIN_WHEEL_RESET_N, true);

    /* Wait on the ready line rather than polling I2C: the datasheet warns that
     * polling during start-up can lock the chip up. */
    if (!wait_for_window() || !write_reg(REG_I2C_SETTINGS, I2C_KEEP_WINDOW)) {
        return false;
    }
    /* That write's own STOP may still have closed the window. */
    platform_delay_ms(1u);
    if (!wait_for_window()) {
        return false;
    }
    for (size_t i = 0; i < sizeof(kSetup) / sizeof(kSetup[0]); ++i) {
        if (!write_reg(kSetup[i].reg, kSetup[i].value)) {
            return false;
        }
    }
    return end_window();
}

static int16_t signal(uint16_t reference, uint16_t counts) {
    int32_t delta = (int32_t)reference - (int32_t)counts;
    if (delta < 0) {
        return 0;
    }
    return (int16_t)(delta > INT16_MAX ? INT16_MAX : delta);
}

bool IQS7222A_Read(IQS7222A_Sample *sample) {
    uint16_t status[4];
    uint16_t counts[4];
    uint16_t reference[4];

    if (!sample || !IQS7222A_Ready()) {
        return false;
    }
    bool ok = read_words(REG_STATUS, status, 4u) &&
              read_words(REG_COUNTS_CH1, counts, 4u) &&
              read_words(REG_LTA_CH1, reference, 4u);
    /* Always close the window, or the chip stops scanning until it times out. */
    ok = end_window() && ok;
    if (!ok) {
        return false;
    }

    /* A finger lowers the count below the resting reference. */
    sample->pads.west  = signal(reference[0], counts[0]);
    sample->pads.north = signal(reference[1], counts[1]);
    sample->pads.south = signal(reference[2], counts[2]);
    sample->pads.east  = signal(reference[3], counts[3]);
    sample->touched = (status[3] & TOUCH_CH1_TO_CH4) != 0u;
    sample->needs_init = (status[0] & STATUS_RESET) != 0u;
    sample->tuning_error = (status[0] & STATUS_ATI_ERROR) != 0u;
    return true;
}
