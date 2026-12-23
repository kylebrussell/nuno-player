#include "nuno/bq25622.h"

#include "nuno/platform.h"

#include <stddef.h>

#define REG_CHARGE_CURRENT  0x02u
#define REG_CHARGE_VOLTAGE  0x04u
#define REG_INPUT_CURRENT   0x06u
#define REG_CONTROL_1       0x16u
#define REG_CONTROL_2       0x17u
#define REG_CONTROL_3       0x18u
#define REG_CONTROL_4       0x19u
#define REG_STATUS_1        0x1Eu
#define REG_FAULT_STATUS    0x1Fu
#define REG_PART_INFO       0x38u

/* About 0.7C for the 1200 mAh cell. */
#define CHARGE_CURRENT_MA   800u
#define CHARGE_VOLTAGE_MV   4200u

#define CONTROL_1_RUN       0xA0u  /* charging on, watchdog off */
#define CONTROL_2_RUN       0x4Eu  /* reset value with input over-voltage at 6.3 V */
#define CONTROL_4_RUN       0x84u  /* 6 A battery peak limit, ILIM pin active */

#define BATFET_MODE_MASK    0x07u
#define BATFET_SHIP_NOW     0x02u  /* ship mode, 25 ms delay instead of 12.5 s */

static bool write8(uint8_t reg, uint8_t value) {
    const uint8_t frame[2] = { reg, value };
    return platform_i2c_write(BQ25622_I2C_ADDR, frame, sizeof(frame));
}

static bool write16(uint8_t reg, uint16_t value) {
    const uint8_t frame[3] = { reg, (uint8_t)value, (uint8_t)(value >> 8) };
    return platform_i2c_write(BQ25622_I2C_ADDR, frame, sizeof(frame));
}

static bool read8(uint8_t reg, uint8_t *value) {
    return platform_i2c_write_read(BQ25622_I2C_ADDR, &reg, 1u, value, 1u);
}

bool BQ25622_Init(void) {
    uint8_t part = 0u;
    if (!read8(REG_PART_INFO, &part) || ((part >> 3) & 0x07u) != 1u) {
        return false;
    }
    return BQ25622_SetInputLimit(BQ25622_DEFAULT_INPUT_MA) &&
           write8(REG_CONTROL_1, CONTROL_1_RUN) &&
           write8(REG_CONTROL_2, CONTROL_2_RUN) &&
           write8(REG_CONTROL_4, CONTROL_4_RUN) &&
           write16(REG_CHARGE_CURRENT, (uint16_t)((CHARGE_CURRENT_MA / 80u) << 6)) &&
           write16(REG_CHARGE_VOLTAGE, (uint16_t)((CHARGE_VOLTAGE_MV / 10u) << 3));
}

bool BQ25622_SetInputLimit(uint16_t milliamps) {
    if (milliamps < 100u) {
        milliamps = 100u;
    } else if (milliamps > 1500u) {
        milliamps = 1500u;
    }
    return write16(REG_INPUT_CURRENT, (uint16_t)((milliamps / 20u) << 4));
}

bool BQ25622_GetStatus(BQ25622_Status *status) {
    uint8_t state = 0u;
    uint8_t fault = 0u;
    if (!status || !read8(REG_STATUS_1, &state) || !read8(REG_FAULT_STATUS, &fault)) {
        return false;
    }
    status->charge = (BQ25622_ChargeState)((state >> 3) & 0x03u);
    status->input_present = (state & 0x07u) != 0u;
    /* Without an input the "not switching" bit is set in normal use. */
    status->fault = status->input_present && (fault & 0xF8u) != 0u;
    status->battery_too_cold = (fault & 0x07u) == 1u;
    status->battery_too_hot = (fault & 0x07u) == 2u;
    return true;
}

bool BQ25622_EnterShipMode(void) {
    uint8_t control = 0u;
    if (!read8(REG_CONTROL_3, &control)) {
        return false;
    }
    return write8(REG_CONTROL_3,
                  (uint8_t)((control & ~BATFET_MODE_MASK) | BATFET_SHIP_NOW));
}
