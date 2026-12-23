#include "fake_board.h"

#include <stdio.h>
#include <string.h>

int g_fake_violations;
const char *g_fake_violation;
bool g_fake_dac_missing;
bool g_fake_dac_pdn_timeout;
bool g_fake_dac_pdn_read_error;
uint8_t g_fake_charger[64];
bool g_fake_charger_write_error;
uint8_t g_fake_gauge[64];

static uint32_t s_now_ms;
static bool s_pins[PLATFORM_PIN_COUNT];

static void violation(const char *what) {
    if (g_fake_violations++ == 0) {
        g_fake_violation = what;
    }
}

/* --- CS43131 --------------------------------------------------------- */

typedef struct { uint32_t reg; uint8_t value; } DacReg;
static DacReg s_dac[128];
static size_t s_dac_count;
static uint32_t s_dac_read_reg;
static uint32_t s_dac_reset_released_ms;

static uint8_t *dac_slot(uint32_t reg) {
    for (size_t i = 0; i < s_dac_count; ++i) {
        if (s_dac[i].reg == reg) {
            return &s_dac[i].value;
        }
    }
    s_dac[s_dac_count] = (DacReg){ reg, 0u };
    return &s_dac[s_dac_count++].value;
}

static void dac_power_on_reset(void) {
    s_dac_count = 0u;
    *dac_slot(0x10000u) = 0x43u;
    *dac_slot(0x10001u) = 0x13u;
    *dac_slot(0x10006u) = 0x06u; /* internal oscillator */
    *dac_slot(0x20000u) = 0xFEu; /* everything powered down */
    *dac_slot(0x80000u) = 0x30u;
    *dac_slot(0xB0000u) = 0x1Eu;
    *dac_slot(0xF0010u) = 0xFFu;
}

uint8_t Fake_DacReg(uint32_t reg) { return *dac_slot(reg); }
void Fake_DacSetReg(uint32_t reg, uint8_t value) { *dac_slot(reg) = value; }

static bool dac_present(void) {
    if (g_fake_dac_missing) {
        return false;
    }
    if (!s_pins[PLATFORM_PIN_EN_1V8] || !s_pins[PLATFORM_PIN_DAC_RESET_N]) {
        violation("DAC addressed while unpowered or in reset");
        return false;
    }
    if (s_now_ms - s_dac_reset_released_ms < 2u) {
        violation("DAC addressed within 1.5 ms of reset");
    }
    return true;
}

static void dac_write(uint32_t reg, uint8_t value) {
    uint8_t power = *dac_slot(0x20000u);
    uint8_t *status = dac_slot(0xF0000u);
    bool hp_on = (power & 0x10u) == 0u;
    bool asp_on = (power & 0x40u) == 0u;

    if (reg == 0x20000u) {
        if ((power & 0x08u) && !(value & 0x08u)) {
            *status |= 0x10u; /* crystal ready */
        }
        if (!hp_on && !(value & 0x10u)) {
            if (value & 0x40u) violation("amplifier on before the serial port");
            if (*dac_slot(0x80032u) != 0x20u) violation("amplifier on without pop-free setup");
        }
        if (hp_on && (value & 0x10u) && !g_fake_dac_pdn_timeout) {
            *status |= 0x01u; /* power-down done */
        }
        if (hp_on && !(value & 0x10u) && (value & 0x40u)) {
            violation("serial port off while the amplifier runs");
        }
    } else if (reg == 0x30001u && (value & 1u)) {
        if (power & 0x04u) violation("PLL started while powered down");
        else *status |= 0x04u;
    } else if (reg == 0x10006u) {
        if ((value & 3u) == 1u && (*dac_slot(0x30001u) & 1u) == 0u) violation("clocked from a stopped PLL");
        if ((value & 3u) == 0u && (power & 0x08u)) violation("clocked from a stopped crystal");
        if (hp_on) violation("clock source changed with the amplifier on");
    } else if ((reg == 0x80000u || reg == 0xB0000u) && hp_on) {
        violation("output range changed with the amplifier on");
    } else if ((reg == 0x1000Bu || reg == 0x1000Du) && asp_on) {
        violation("serial port reconfigured while running");
    }
    *dac_slot(reg) = value;
}

/* --- IQS7222A -------------------------------------------------------- */

typedef struct { uint16_t reg; uint16_t value; } WheelReg;
static WheelReg s_wheel[128];
static size_t s_wheel_count;
static uint32_t s_wheel_next_window_ms;

static uint16_t *wheel_slot(uint16_t reg) {
    for (size_t i = 0; i < s_wheel_count; ++i) {
        if (s_wheel[i].reg == reg) {
            return &s_wheel[i].value;
        }
    }
    s_wheel[s_wheel_count] = (WheelReg){ reg, 0u };
    return &s_wheel[s_wheel_count++].value;
}

uint16_t Fake_WheelReg(uint16_t reg) { return *wheel_slot(reg); }
void Fake_WheelSetReg(uint16_t reg, uint16_t value) { *wheel_slot(reg) = value; }
void Fake_WheelOpenWindow(void) { s_pins[PLATFORM_PIN_WHEEL_READY_N] = false; }

static void wheel_close(void) {
    s_pins[PLATFORM_PIN_WHEEL_READY_N] = true;
    /* Streams until told to run in stream-in-touch mode. */
    s_wheel_next_window_ms = ((*wheel_slot(0xD0u) >> 6) == 0u) ? s_now_ms + 16u : 0u;
}

static void wheel_power_on_reset(void) {
    s_wheel_count = 0u;
    *wheel_slot(0x10u) = 0x0008u;
    *wheel_slot(0xD0u) = 0x0030u;
    *wheel_slot(0xDCu) = 0x000Cu;
    s_pins[PLATFORM_PIN_WHEEL_READY_N] = true;
    s_wheel_next_window_ms = s_now_ms + 20u;
}

static bool wheel_open(void) {
    if (s_pins[PLATFORM_PIN_WHEEL_READY_N]) {
        violation("wheel addressed outside a communication window");
        return false;
    }
    return true;
}

static bool wheel_write(const uint8_t *data, size_t length) {
    if (!wheel_open()) {
        return false;
    }
    if (length == 1u && data[0] == 0xFFu) {
        wheel_close();
        return true;
    }
    size_t address_bytes = (data[0] & 0x80u) && length == 4u ? 2u : 1u;
    uint16_t reg = (address_bytes == 2u) ? (uint16_t)((data[0] << 8) | data[1]) : data[0];
    if (length != address_bytes + 2u) {
        violation("wheel write of the wrong length");
        return false;
    }
    /* A STOP is judged by the setting in force before the write. */
    bool stop_closes = (*wheel_slot(0xDCu) & 1u) == 0u;
    uint16_t value = (uint16_t)(data[address_bytes] | (data[address_bytes + 1u] << 8));
    if (reg == 0xD0u) {
        if (value & 1u) {
            *wheel_slot(0x10u) &= (uint16_t)~0x0008u;
        }
        value &= (uint16_t)~0x0007u; /* self-clearing commands */
    }
    *wheel_slot(reg) = value;
    if (stop_closes) {
        wheel_close();
    }
    return true;
}

/* --- platform.h ------------------------------------------------------ */

void Fake_Reset(void) {
    g_fake_violations = 0;
    g_fake_violation = "";
    g_fake_dac_missing = false;
    g_fake_dac_pdn_timeout = false;
    g_fake_dac_pdn_read_error = false;
    s_now_ms = 1000u;
    memset(s_pins, 1, sizeof(s_pins));
    memset(g_fake_charger, 0, sizeof(g_fake_charger));
    g_fake_charger_write_error = false;
    memset(g_fake_gauge, 0, sizeof(g_fake_gauge));
    s_pins[PLATFORM_PIN_DAC_RESET_N] = false;
    g_fake_charger[0x38] = 0x0Au;
    g_fake_gauge[0x09] = 0x12u;
    dac_power_on_reset();
    wheel_power_on_reset();
}

void Fake_SetPin(PlatformPin pin, bool level) { s_pins[pin] = level; }
bool Fake_GetPin(PlatformPin pin) { return s_pins[pin]; }

bool platform_i2c_init(void) { return true; }
bool platform_gpio_init(void) { return true; }
bool platform_gpio_read(uint8_t pin) { return s_pins[pin]; }

void platform_gpio_write(uint8_t pin, bool state) {
    if (pin == PLATFORM_PIN_DAC_RESET_N && state && !s_pins[pin]) {
        dac_power_on_reset();
        s_dac_reset_released_ms = s_now_ms;
    }
    if (pin == PLATFORM_PIN_WHEEL_RESET_N && state && !s_pins[pin]) {
        wheel_power_on_reset();
    }
    s_pins[pin] = state;
}

uint32_t platform_get_time_ms(void) { return s_now_ms; }

void platform_delay_ms(uint32_t ms) {
    s_now_ms += ms;
    if (s_wheel_next_window_ms != 0u && s_now_ms >= s_wheel_next_window_ms) {
        s_wheel_next_window_ms = 0u;
        s_pins[PLATFORM_PIN_WHEEL_READY_N] = false;
    }
}

static uint8_t *register_file(uint8_t addr) {
    return addr == 0x6Bu ? g_fake_charger : addr == 0x36u ? g_fake_gauge : NULL;
}

bool platform_i2c_write(uint8_t addr, const uint8_t *data, size_t len) {
    if (addr == 0x30u) {
        if (!dac_present()) {
            return false;
        }
        uint32_t reg = ((uint32_t)data[0] << 16) | ((uint32_t)data[1] << 8) | data[2];
        if (len == 4u) {
            s_dac_read_reg = reg;
        } else if (len == 5u) {
            dac_write(reg, data[4]);
        } else {
            violation("DAC frame of the wrong length");
        }
        return true;
    }
    if (addr == 0x44u) {
        return wheel_write(data, len);
    }
    uint8_t *file = register_file(addr);
    if (!file || (file == g_fake_charger && g_fake_charger_write_error)) {
        return false;
    }
    memcpy(&file[data[0]], &data[1], len - 1u);
    return true;
}

bool platform_i2c_read(uint8_t addr, uint8_t *data, size_t len) {
    if (addr != 0x30u || len != 1u || !dac_present()) {
        return false;
    }
    *data = *dac_slot(s_dac_read_reg);
    if (s_dac_read_reg == 0xF0000u) {
        if (g_fake_dac_pdn_read_error && (*data & 0x01u)) {
            return false;
        }
        *dac_slot(0xF0000u) = 0u; /* clears on read */
    }
    return true;
}

bool platform_i2c_write_read(uint8_t addr, const uint8_t *reg, size_t reg_len,
                             uint8_t *data, size_t len) {
    if (addr == 0x44u) {
        if (reg_len != 1u || !wheel_open()) {
            return false;
        }
        for (size_t i = 0; i < len; ++i) {
            uint16_t word = *wheel_slot((uint16_t)(reg[0] + i / 2u));
            data[i] = (uint8_t)((i & 1u) ? word >> 8 : word);
        }
        if ((*wheel_slot(0xDCu) & 1u) == 0u) {
            wheel_close();
        }
        return true;
    }
    uint8_t *file = register_file(addr);
    if (!file || reg_len != 1u) {
        return false;
    }
    memcpy(data, &file[reg[0]], len);
    return true;
}
