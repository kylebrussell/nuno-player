#include "nuno/cs43131.h"

#include "nuno/platform.h"

#include <math.h>
#include <stddef.h>

/* PWDN_CTRL bits: 1 = block powered down. Unused blocks (XSP, DSD, CLKOUT) are
 * never powered up. */
#define PDN_ASP       0x40u
#define PDN_HP        0x10u
#define PDN_XTAL      0x08u
#define PDN_PLL       0x04u
#define PDN_ALL       0xFEu

/* INT_STATUS_1 bits; INT_MASK_1 uses the same positions, 1 = masked. */
#define INT_XTAL_READY 0x10u
#define INT_XTAL_ERROR 0x08u
#define INT_PLL_READY  0x04u
#define INT_PLL_ERROR  0x02u
#define INT_PDN_DONE   0x01u

/* SYS_CLK_CTRL: bit 2 set = 22.5792 MHz internal clock, clear = 24.576 MHz.
 * Bits 1:0 pick the source: 0 crystal, 1 PLL, 2 internal RC. */
#define MCLK_22M_XTAL 0x04u
#define MCLK_24M_PLL  0x01u
#define MCLK_22M_RCO  0x06u

#define PCM_PATH_1_RUN  0xECu   /* ramp down, ganged volume, soft ramp, auto-mute */
#define PCM_PATH_1_MUTE 0x03u

typedef struct {
    uint32_t rate;
    uint8_t  rate_code;    /* ASP_RATE */
    uint8_t  sclk_divider; /* internal clock / 64fs */
    bool     needs_pll;
} RateConfig;

static const RateConfig kRates[] = {
    { 32000u,  0u, 12u, true  },
    { 44100u,  1u, 8u,  false },
    { 48000u,  2u, 8u,  true  },
    { 88200u,  3u, 4u,  false },
    { 96000u,  4u, 4u,  true  },
    { 176400u, 5u, 2u,  false },
    { 192000u, 6u, 2u,  true  },
};

typedef struct {
    uint32_t reg;
    uint8_t  value;
} RegValue;

static uint8_t s_pwdn = PDN_ALL;
static uint8_t s_attenuation = 0u;
static bool s_muted = false;
static bool s_powered = false;
static bool s_ready = false;

static const RateConfig *find_rate(uint32_t sample_rate) {
    for (size_t i = 0; i < sizeof(kRates) / sizeof(kRates[0]); ++i) {
        if (kRates[i].rate == sample_rate) {
            return &kRates[i];
        }
    }
    return NULL;
}

/* Every access is a 24-bit register address plus a control byte. Zero selects
 * no auto-increment and 8-bit data. */
static bool write_reg(uint32_t reg, uint8_t value) {
    uint8_t frame[5] = {
        (uint8_t)(reg >> 16), (uint8_t)(reg >> 8), (uint8_t)reg, 0u, value
    };
    return platform_i2c_write(CS43131_I2C_ADDR, frame, sizeof(frame));
}

/* Reads start with a write that stops after the control byte (DS1155F2 4.14). */
static bool read_reg(uint32_t reg, uint8_t *value) {
    uint8_t frame[4] = {
        (uint8_t)(reg >> 16), (uint8_t)(reg >> 8), (uint8_t)reg, 0u
    };
    return platform_i2c_write(CS43131_I2C_ADDR, frame, sizeof(frame)) &&
           platform_i2c_read(CS43131_I2C_ADDR, value, 1u);
}

static bool write_table(const RegValue *table, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (!write_reg(table[i].reg, table[i].value)) {
            return false;
        }
    }
    return true;
}

static bool set_power(uint8_t pwdn) {
    if (!write_reg(CS43131_REG_PWDN_CTRL, pwdn)) {
        return false;
    }
    s_pwdn = pwdn;
    return true;
}

/* Unmask `wanted` (and optionally `error`), then poll the sticky status register
 * until it appears. Reading clears the register, so callers must clear stale
 * bits before starting the operation they wait on. */
static bool wait_status(uint8_t wanted, uint8_t error, uint32_t timeout_ms) {
    for (uint32_t waited = 0; waited <= timeout_ms; ++waited) {
        uint8_t status = 0u;
        if (!read_reg(CS43131_REG_INT_STATUS_1, &status)) {
            return false;
        }
        if (status & wanted) {
            return true;
        }
        if (status & error) {
            return false;
        }
        platform_delay_ms(1u);
    }
    return false;
}

static bool clear_and_unmask(uint8_t bits) {
    uint8_t ignored;
    return read_reg(CS43131_REG_INT_STATUS_1, &ignored) &&
           write_reg(CS43131_REG_INT_MASK_1, (uint8_t)~bits);
}

static bool apply_volume(void) {
    return write_reg(CS43131_REG_PCM_VOL_B, s_attenuation) &&
           write_reg(CS43131_REG_PCM_VOL_A, s_attenuation) &&
           write_reg(CS43131_REG_PCM_PATH_1,
                     (uint8_t)(PCM_PATH_1_RUN | (s_muted ? PCM_PATH_1_MUTE : 0u)));
}

/* 22.5792 MHz crystal to 24.576 MHz (DS1155F2 table 4-4). */
static bool start_pll(void) {
    static const RegValue setup[] = {
        { CS43131_REG_PLL_PREDIV,    0x03u }, /* /8 */
        { CS43131_REG_PLL_OUT_DIV,   0x08u },
        { CS43131_REG_PLL_FRAC_0,    0x00u },
        { CS43131_REG_PLL_FRAC_1,    0xF7u },
        { CS43131_REG_PLL_FRAC_2,    0x06u },
        { CS43131_REG_PLL_INT,       0x44u },
        { CS43131_REG_PLL_MODE,      0x01u },
        { CS43131_REG_PLL_CAL_RATIO, 0x8Bu },
    };
    if (!set_power((uint8_t)(s_pwdn & ~PDN_PLL)) ||
        !write_table(setup, sizeof(setup) / sizeof(setup[0])) ||
        !clear_and_unmask(INT_PLL_READY | INT_PLL_ERROR) ||
        !write_reg(CS43131_REG_PLL_START, 0x01u)) {
        return false;
    }
    return wait_status(INT_PLL_READY, INT_PLL_ERROR, 20u);
}

static bool stop_pll(void) {
    return write_reg(CS43131_REG_PLL_START, 0x00u) &&
           set_power((uint8_t)(s_pwdn | PDN_PLL));
}

bool CS43131_SupportsRate(uint32_t sample_rate) {
    return find_rate(sample_rate) != NULL;
}

static bool set_sample_rate(uint32_t sample_rate) {
    const RateConfig *cfg = find_rate(sample_rate);
    if (!cfg || s_powered) {
        return false;
    }

    /* Park on the internal oscillator so the PLL can be changed safely. */
    if (!write_reg(CS43131_REG_SYS_CLK_CTRL, MCLK_22M_RCO)) {
        return false;
    }
    platform_delay_ms(1u); /* datasheet asks for 150 us after a source change */

    bool pll_running = (s_pwdn & PDN_PLL) == 0u;
    if (cfg->needs_pll && !pll_running) {
        if (!start_pll()) {
            return false;
        }
    } else if (!cfg->needs_pll && pll_running) {
        if (!stop_pll()) {
            return false;
        }
    }
    if (!write_reg(CS43131_REG_SYS_CLK_CTRL,
                   cfg->needs_pll ? MCLK_24M_PLL : MCLK_22M_XTAL)) {
        return false;
    }
    platform_delay_ms(1u);

    /* I2S master, two 32-bit slots per frame: SCLK is always 64 fs. */
    const RegValue asp[] = {
        { CS43131_REG_ASP_RATE,            cfg->rate_code },
        { CS43131_REG_ASP_BITSIZE,         0x04u },
        { CS43131_REG_ASP_NUM_1,           0x01u },
        { CS43131_REG_ASP_NUM_1 + 1u,      0x00u },
        { CS43131_REG_ASP_DEN_1,           cfg->sclk_divider },
        { CS43131_REG_ASP_DEN_1 + 1u,      0x00u },
        { CS43131_REG_ASP_LRCK_HI_1,       0x1Fu },
        { CS43131_REG_ASP_LRCK_HI_1 + 1u,  0x00u },
        { CS43131_REG_ASP_LRCK_PER_1,      0x3Fu },
        { CS43131_REG_ASP_LRCK_PER_1 + 1u, 0x00u },
        { CS43131_REG_ASP_CLOCK,           0x1Cu },
        { CS43131_REG_ASP_FRAME,           0x0Au },
        { CS43131_REG_ASP_CH1_LOC,         0x00u },
        { CS43131_REG_ASP_CH2_LOC,         0x00u },
        { CS43131_REG_ASP_CH1_EN,          0x07u },
        { CS43131_REG_ASP_CH2_EN,          0x0Fu },
        { CS43131_REG_PAD_INTF,            0x02u }, /* drive the ASP clock pins */
    };
    return write_table(asp, sizeof(asp) / sizeof(asp[0]));
}

bool CS43131_SetSampleRate(uint32_t sample_rate) {
    return s_ready && set_sample_rate(sample_rate);
}

static void hold_in_reset(void) {
    platform_gpio_write(PLATFORM_PIN_DAC_RESET_N, false);
    s_ready = false;
    s_powered = false;
    s_pwdn = PDN_ALL;
}

bool CS43131_Init(uint32_t sample_rate) {
    hold_in_reset();
    platform_delay_ms(1u);
    platform_gpio_write(PLATFORM_PIN_DAC_RESET_N, true);
    platform_delay_ms(2u); /* 1.5 ms minimum before the first I2C access */

    uint8_t id_ab = 0u;
    uint8_t id_cd = 0u;
    if (!read_reg(CS43131_REG_DEVID_AB, &id_ab) ||
        !read_reg(CS43131_REG_DEVID_AB + 1u, &id_cd) ||
        id_ab != 0x43u || id_cd != 0x13u) {
        return false;
    }

    /* 0x02 is the 15 uA bias the fitted NDK NX2016SA needs (DS1155F2 table 5-1).
     * The datasheet's example code uses 0x04, which is for a different crystal. */
    if (!write_reg(CS43131_REG_CRYSTAL_SET, 0x02u) ||
        !clear_and_unmask(INT_XTAL_READY | INT_XTAL_ERROR) ||
        !set_power((uint8_t)(PDN_ALL & ~PDN_XTAL)) ||
        !wait_status(INT_XTAL_READY, INT_XTAL_ERROR, 50u)) {
        return false;
    }

    /*
     * Headphone output: 1 Vrms full scale, about 31 mW into 32 ohms, with the
     * high-voltage rail off. The chip resets to 1.73 V with that rail on, which
     * the datasheet allows only for loads of 600 ohms and up.
     */
    static const RegValue output[] = {
        { CS43131_REG_PCM_FILTER,  0x02u },
        { CS43131_REG_PCM_PATH_2,  0x00u },
        { CS43131_REG_CLASS_H,     0x1Cu },
        { CS43131_REG_HP_OUT_CTRL, 0x10u },
        { CS43131_REG_HP_DETECT,   0x04u },
        { CS43131_REG_HP_DETECT,   0xC4u }, /* enable after setting debounce */
    };
    if (!write_table(output, sizeof(output) / sizeof(output[0])) ||
        !apply_volume() ||
        !set_sample_rate(sample_rate)) {
        return false;
    }

    s_ready = true;
    return true;
}

bool CS43131_PowerUp(void) {
    if (!s_ready) {
        return false;
    }
    if (s_powered) {
        return true;
    }
    if (!write_reg(CS43131_REG_POPFREE_1, 0x99u) ||
        !write_reg(CS43131_REG_POPFREE_2, 0x20u) ||
        !set_power((uint8_t)(s_pwdn & ~PDN_ASP)) ||
        !set_power((uint8_t)(s_pwdn & ~PDN_HP))) {
        hold_in_reset();
        return false;
    }
    platform_delay_ms(12u);
    if (!write_reg(CS43131_REG_POPFREE_2, 0x00u) ||
        !write_reg(CS43131_REG_POPFREE_1, 0x00u)) {
        hold_in_reset();
        return false;
    }
    s_powered = true;
    return true;
}

bool CS43131_PowerDown(void) {
    if (!s_ready) {
        return false;
    }
    if (!s_powered) {
        return true;
    }
    /* DS1155F2 §4.1.9: disabling ASP before PDN_DONE can hang the DAC.
     * If the sequence fails, only a fresh initialization can release reset. */
    if (!clear_and_unmask(INT_PDN_DONE) ||
        !set_power((uint8_t)(s_pwdn | PDN_HP)) ||
        !wait_status(INT_PDN_DONE, 0u, 200u) ||
        !set_power((uint8_t)(s_pwdn | PDN_ASP))) {
        hold_in_reset();
        return false;
    }
    s_powered = false;
    return true;
}

bool CS43131_IsPoweredUp(void) {
    return s_powered;
}

bool CS43131_SetAttenuation(uint8_t half_db_steps) {
    s_attenuation = (half_db_steps > CS43131_ATTENUATION_MAX)
                        ? CS43131_ATTENUATION_MAX : half_db_steps;
    return s_ready && apply_volume();
}

bool CS43131_SetMute(bool mute) {
    s_muted = mute;
    return s_ready && apply_volume();
}

uint8_t CS43131_PercentToAttenuation(uint8_t percent) {
    if (percent >= 100u) {
        return 0u;
    }
    if (percent == 0u) {
        return CS43131_ATTENUATION_MAX;
    }
    /* gain = (p/100)^2, so attenuation is 40*log10(100/p) dB, in 0.5 dB steps. */
    return (uint8_t)lroundf(80.0f * log10f(100.0f / (float)percent));
}

bool CS43131_HeadphonesPresent(bool *present) {
    uint8_t status = 0u;
    if (!present || !s_ready || !read_reg(CS43131_REG_HP_STATUS, &status)) {
        return false;
    }
    *present = (status & 0x40u) != 0u;
    return true;
}
