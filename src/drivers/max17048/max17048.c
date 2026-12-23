#include "nuno/max17048.h"

#include "nuno/platform.h"

#include <stddef.h>

#define REG_VCELL   0x02u
#define REG_SOC     0x04u
#define REG_VERSION 0x08u
#define REG_CONFIG  0x0Cu
#define REG_VALRT   0x14u
#define REG_VRESET  0x18u
#define REG_STATUS  0x1Au

#define CONFIG_RCOMP 0x97u /* the reset value; the chip needs it for its estimate */

/* Registers are 16 bits, most significant byte first. */
static bool read_reg(uint8_t reg, uint16_t *value) {
    uint8_t raw[2];
    if (!platform_i2c_write_read(MAX17048_I2C_ADDR, &reg, 1u, raw, sizeof(raw))) {
        return false;
    }
    *value = (uint16_t)(((uint16_t)raw[0] << 8) | raw[1]);
    return true;
}

static bool write_reg(uint8_t reg, uint8_t high, uint8_t low) {
    const uint8_t frame[3] = { reg, high, low };
    return platform_i2c_write(MAX17048_I2C_ADDR, frame, sizeof(frame));
}

bool MAX17048_Init(void) {
    uint16_t version = 0u;
    if (!read_reg(REG_VERSION, &version) || (version & 0xFFF0u) != 0x0010u) {
        return false;
    }
    /* Reset threshold 2.5 V, the datasheet's value for a built-in battery. */
    return write_reg(REG_VRESET, 62u << 1, 0u);
}

bool MAX17048_Read(MAX17048_Sample *sample) {
    return sample && read_reg(REG_SOC, &sample->percent_256) && read_reg(REG_VCELL, &sample->vcell);
}

uint8_t MAX17048_Percent(const MAX17048_Sample *sample) {
    uint32_t rounded = ((uint32_t)sample->percent_256 + 128u) / 256u;
    return (uint8_t)(rounded > 100u ? 100u : rounded);
}

bool MAX17048_IsLow(const MAX17048_Sample *sample, uint8_t percent, uint16_t millivolts) {
    /* One VCELL count is 5/64 mV. */
    return sample->percent_256 < 256u * percent || 5u * sample->vcell < 64u * millivolts;
}

bool MAX17048_SetLowAlert(uint8_t percent, uint16_t millivolts) {
    if (percent < 1u || percent > 32u) {
        return false;
    }
    /* Keep the upper voltage limit out of reach and clear ALRT last. */
    return write_reg(REG_VALRT, (uint8_t)(millivolts / 20u), 0xFFu) &&
           write_reg(REG_STATUS, 0u, 0u) &&
           write_reg(REG_CONFIG, CONFIG_RCOMP, (uint8_t)(32u - percent));
}
