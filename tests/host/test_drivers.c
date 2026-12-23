#include "fake_board.h"
#include "unity.h"

#include "nuno/audio_codec.h"
#include "nuno/bq25622.h"
#include "nuno/cs43131.h"
#include "nuno/iqs7222a.h"
#include "nuno/max17048.h"
#include "nuno/st7789.h"

#include <string.h>

void setUp(void) { Fake_Reset(); }
void tearDown(void) { TEST_ASSERT_EQUAL_MESSAGE(0, g_fake_violations, g_fake_violation); }

/* --- CS43131 --------------------------------------------------------- */

static void test_dac_44k_runs_from_the_crystal(void) {
    TEST_ASSERT_TRUE(CS43131_Init(44100u));
    TEST_ASSERT_EQUAL_HEX8(0x04, Fake_DacReg(CS43131_REG_SYS_CLK_CTRL));
    TEST_ASSERT_EQUAL_HEX8(0x01, Fake_DacReg(CS43131_REG_ASP_RATE));
    TEST_ASSERT_EQUAL_HEX8(8, Fake_DacReg(CS43131_REG_ASP_DEN_1));
    TEST_ASSERT_EQUAL_HEX8(0x1C, Fake_DacReg(CS43131_REG_ASP_CLOCK)); /* master */
    TEST_ASSERT_EQUAL_HEX8(0xF6, Fake_DacReg(CS43131_REG_PWDN_CTRL)); /* crystal only */
    TEST_ASSERT_EQUAL_HEX8(0x02, Fake_DacReg(CS43131_REG_CRYSTAL_SET));
}

static void test_dac_output_is_limited_for_headphones(void) {
    TEST_ASSERT_TRUE(CS43131_Init(44100u));
    TEST_ASSERT_EQUAL_HEX8(0x10, Fake_DacReg(CS43131_REG_HP_OUT_CTRL));
    TEST_ASSERT_EQUAL_HEX8(0, Fake_DacReg(CS43131_REG_CLASS_H) & 0x02);
}

static void test_dac_moves_between_rate_families(void) {
    static const struct { uint32_t rate; uint8_t code, divider, clock; } kCases[] = {
        { 48000u, 2, 8, 0x01 }, { 96000u, 4, 4, 0x01 }, { 88200u, 3, 4, 0x04 },
        { 176400u, 5, 2, 0x04 }, { 192000u, 6, 2, 0x01 }, { 32000u, 0, 12, 0x01 },
        { 44100u, 1, 8, 0x04 },
    };
    TEST_ASSERT_TRUE(CS43131_Init(44100u));
    for (size_t i = 0; i < sizeof(kCases) / sizeof(kCases[0]); ++i) {
        TEST_ASSERT_TRUE(CS43131_SetSampleRate(kCases[i].rate));
        TEST_ASSERT_EQUAL_HEX8(kCases[i].code, Fake_DacReg(CS43131_REG_ASP_RATE));
        TEST_ASSERT_EQUAL_HEX8(kCases[i].divider, Fake_DacReg(CS43131_REG_ASP_DEN_1));
        TEST_ASSERT_EQUAL_HEX8(kCases[i].clock, Fake_DacReg(CS43131_REG_SYS_CLK_CTRL));
        /* The PLL only burns power when it is needed. */
        TEST_ASSERT_EQUAL_HEX8(kCases[i].clock == 0x01 ? 0 : 0x04,
                               Fake_DacReg(CS43131_REG_PWDN_CTRL) & 0x04);
    }
    TEST_ASSERT_FALSE(CS43131_SetSampleRate(22050u));
}

static void test_dac_power_sequence(void) {
    TEST_ASSERT_FALSE(CS43131_PowerUp()); /* not initialised */
    TEST_ASSERT_TRUE(CS43131_Init(44100u));
    TEST_ASSERT_TRUE(CS43131_PowerUp());
    TEST_ASSERT_EQUAL_HEX8(0xA6, Fake_DacReg(CS43131_REG_PWDN_CTRL));
    TEST_ASSERT_EQUAL_HEX8(0, Fake_DacReg(CS43131_REG_POPFREE_1));
    TEST_ASSERT_FALSE(CS43131_SetSampleRate(48000u)); /* must be off first */
    TEST_ASSERT_TRUE(CS43131_PowerDown());
    TEST_ASSERT_EQUAL_HEX8(0xF6, Fake_DacReg(CS43131_REG_PWDN_CTRL));
}

static void test_dac_missing_or_wrong_chip(void) {
    g_fake_dac_missing = true;
    TEST_ASSERT_FALSE(CS43131_Init(44100u));
}

static void test_dac_power_down_requires_confirmation_before_stopping_asp(void) {
    for (int i = 0; i < 2; ++i) {
        TEST_ASSERT_TRUE(CS43131_Init(44100u));
        TEST_ASSERT_TRUE(CS43131_PowerUp());
        g_fake_dac_pdn_timeout = (i == 0);
        g_fake_dac_pdn_read_error = (i == 1);
        TEST_ASSERT_FALSE(CS43131_PowerDown());
        /* The last power write disabled HP only. Reset is held until Init. */
        TEST_ASSERT_EQUAL_HEX8(0xB6, Fake_DacReg(CS43131_REG_PWDN_CTRL));
        TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_DAC_RESET_N));
        TEST_ASSERT_FALSE(CS43131_IsPoweredUp());
        TEST_ASSERT_FALSE(CS43131_PowerUp());
        TEST_ASSERT_FALSE(CS43131_SetSampleRate(48000u));
    }
}

static void test_dac_jack_state(void) {
    bool present = false;
    TEST_ASSERT_TRUE(CS43131_Init(44100u));
    TEST_ASSERT_EQUAL_HEX8(0xC4, Fake_DacReg(CS43131_REG_HP_DETECT));
    Fake_DacSetReg(CS43131_REG_HP_STATUS, 0x40);
    TEST_ASSERT_TRUE(CS43131_HeadphonesPresent(&present));
    TEST_ASSERT_TRUE(present);
}

static void test_volume_curve(void) {
    TEST_ASSERT_EQUAL_UINT8(0, CS43131_PercentToAttenuation(100));
    TEST_ASSERT_EQUAL_UINT8(24, CS43131_PercentToAttenuation(50)); /* -12 dB */
    TEST_ASSERT_EQUAL_UINT8(80, CS43131_PercentToAttenuation(10)); /* -40 dB */
    TEST_ASSERT_EQUAL_UINT8(CS43131_ATTENUATION_MAX, CS43131_PercentToAttenuation(0));
    for (uint8_t p = 1; p <= 100; ++p) {
        TEST_ASSERT_TRUE(CS43131_PercentToAttenuation(p) <= CS43131_PercentToAttenuation(p - 1));
    }
}

static void test_codec_keeps_playing_and_keeps_volume_across_rates(void) {
    TEST_ASSERT_TRUE(AudioCodec_HasHardwareVolume());
    TEST_ASSERT_TRUE(AudioCodec_Init(44100u, 16));
    TEST_ASSERT_TRUE(AudioCodec_SetVolume(50));
    TEST_ASSERT_TRUE(AudioCodec_PowerUp());
    TEST_ASSERT_TRUE(AudioCodec_Init(48000u, 16));
    TEST_ASSERT_TRUE(CS43131_IsPoweredUp());
    TEST_ASSERT_EQUAL_UINT8(24, Fake_DacReg(CS43131_REG_PCM_VOL_A));
    TEST_ASSERT_EQUAL_UINT8(24, Fake_DacReg(CS43131_REG_PCM_VOL_B));
    TEST_ASSERT_TRUE(AudioCodec_SetVolume(0));
    TEST_ASSERT_EQUAL_HEX8(0x03, Fake_DacReg(CS43131_REG_PCM_PATH_1) & 0x03);
    TEST_ASSERT_TRUE(AudioCodec_PowerDown());
    TEST_ASSERT_FALSE(AudioCodec_Init(11025u, 16));
}

/* --- IQS7222A -------------------------------------------------------- */

static void test_wheel_setup_survives_the_window_protocol(void) {
    TEST_ASSERT_TRUE(IQS7222A_Init());
    TEST_ASSERT_FALSE(IQS7222A_Ready()); /* window handed back */
    TEST_ASSERT_EQUAL_HEX16(0x000D, Fake_WheelReg(0xDC));
    TEST_ASSERT_EQUAL_HEX16(0x00B0, Fake_WheelReg(0xD0)); /* stream in touch, auto power */
    TEST_ASSERT_EQUAL_HEX16(0, Fake_WheelReg(0x10) & 0x0008);
    TEST_ASSERT_EQUAL_HEX16(0x191B, Fake_WheelReg(0xA100));
    TEST_ASSERT_EQUAL_HEX16(0, Fake_WheelReg(0xA500) & 0x0100); /* unused channel off */
}

static void test_wheel_reads_pads_in_board_order(void) {
    IQS7222A_Sample sample;
    TEST_ASSERT_TRUE(IQS7222A_Init());
    TEST_ASSERT_FALSE(IQS7222A_Read(&sample)); /* no window, no bus traffic */

    for (uint16_t i = 0; i < 4u; ++i) {
        Fake_WheelSetReg((uint16_t)(0x31u + i), 500u);
    }
    Fake_WheelSetReg(0x21, 490); /* W */
    Fake_WheelSetReg(0x22, 480); /* N */
    Fake_WheelSetReg(0x23, 510); /* S, noise above the reference */
    Fake_WheelSetReg(0x24, 440); /* E */
    Fake_WheelSetReg(0x13, 0x0010);
    Fake_WheelOpenWindow();
    TEST_ASSERT_TRUE(IQS7222A_Read(&sample));
    TEST_ASSERT_EQUAL_INT16(10, sample.pads.west);
    TEST_ASSERT_EQUAL_INT16(20, sample.pads.north);
    TEST_ASSERT_EQUAL_INT16(0, sample.pads.south);
    TEST_ASSERT_EQUAL_INT16(60, sample.pads.east);
    TEST_ASSERT_TRUE(sample.touched);
    TEST_ASSERT_FALSE(sample.needs_init);
    TEST_ASSERT_FALSE(IQS7222A_Ready());
}

static void test_wheel_reports_an_unexpected_reset(void) {
    IQS7222A_Sample sample;
    TEST_ASSERT_TRUE(IQS7222A_Init());
    Fake_WheelSetReg(0x10, 0x0008);
    Fake_WheelOpenWindow();
    TEST_ASSERT_TRUE(IQS7222A_Read(&sample));
    TEST_ASSERT_TRUE(sample.needs_init);
}

/* --- BQ25622 --------------------------------------------------------- */

static uint16_t charger16(uint8_t reg) {
    return (uint16_t)(g_fake_charger[reg] | (g_fake_charger[reg + 1] << 8));
}

static void test_charger_limits(void) {
    TEST_ASSERT_TRUE(BQ25622_Init());
    TEST_ASSERT_EQUAL_UINT(800, ((charger16(0x02) >> 6) & 0x3F) * 80);
    TEST_ASSERT_EQUAL_UINT(4200, ((charger16(0x04) >> 3) & 0x1FF) * 10);
    TEST_ASSERT_EQUAL_HEX8(0x20, g_fake_charger[0x16] & 0x33); /* on, no HIZ, no watchdog */
    TEST_ASSERT_EQUAL_HEX8(0x04, g_fake_charger[0x19] & 0x04); /* ILIM pin clamp */
    TEST_ASSERT_TRUE(BQ25622_SetInputLimit(500));
    TEST_ASSERT_EQUAL_UINT(500, ((charger16(0x06) >> 4) & 0xFF) * 20);
    TEST_ASSERT_TRUE(BQ25622_SetInputLimit(3000));
    TEST_ASSERT_EQUAL_UINT(1500, ((charger16(0x06) >> 4) & 0xFF) * 20);
}

static void test_charger_status(void) {
    BQ25622_Status status;
    g_fake_charger[0x1F] = 0x80; /* normal on battery, not a fault */
    TEST_ASSERT_TRUE(BQ25622_GetStatus(&status));
    TEST_ASSERT_FALSE(status.input_present);
    TEST_ASSERT_FALSE(status.fault);
    g_fake_charger[0x1E] = 0x0C;
    g_fake_charger[0x1F] = 0x02;
    TEST_ASSERT_TRUE(BQ25622_GetStatus(&status));
    TEST_ASSERT_TRUE(status.input_present);
    TEST_ASSERT_EQUAL(BQ25622_CHARGING, status.charge);
    TEST_ASSERT_TRUE(status.battery_too_hot);
}

static void test_charger_ship_mode_and_wrong_chip(void) {
    g_fake_charger[0x18] = 0x04;
    TEST_ASSERT_TRUE(BQ25622_EnterShipMode());
    TEST_ASSERT_EQUAL_HEX8(0x02, g_fake_charger[0x18]);
    g_fake_charger[0x38] = 0x02; /* BQ25620 */
    TEST_ASSERT_FALSE(BQ25622_Init());
}

/* --- MAX17048 -------------------------------------------------------- */

static void test_gauge(void) {
    uint8_t percent = 0;
    uint16_t millivolts = 0;
    TEST_ASSERT_TRUE(MAX17048_Init());
    TEST_ASSERT_EQUAL_HEX8(0x7C, g_fake_gauge[0x18]);
    g_fake_gauge[0x02] = 0xD0; /* 0xD000 * 78.125 uV = 4160 mV */
    g_fake_gauge[0x04] = 55;
    g_fake_gauge[0x05] = 0x80;
    TEST_ASSERT_TRUE(MAX17048_ReadPercent(&percent));
    TEST_ASSERT_EQUAL_UINT8(56, percent);
    TEST_ASSERT_TRUE(MAX17048_ReadMillivolts(&millivolts));
    TEST_ASSERT_EQUAL_UINT16(4160, millivolts);
    g_fake_gauge[0x04] = 103; /* reads past 100 just after a full charge */
    TEST_ASSERT_TRUE(MAX17048_ReadPercent(&percent));
    TEST_ASSERT_EQUAL_UINT8(100, percent);
}

/* --- ST7789 ---------------------------------------------------------- */

static uint8_t s_commands[32];
static uint8_t s_params[32][4];
static size_t s_command_count;
static size_t s_pixel_count;

static void lcd_reset(bool asserted) { (void)asserted; }
static bool lcd_command(uint8_t command, const uint8_t *params, size_t count) {
    s_commands[s_command_count] = command;
    if (count) {
        memcpy(s_params[s_command_count], params, count);
    }
    s_command_count++;
    return true;
}
static bool lcd_pixels(const uint16_t *pixels, size_t count) {
    (void)pixels;
    s_pixel_count += count;
    return true;
}

static void test_display_window_is_centred_in_controller_memory(void) {
    static const ST7789_Bus bus = { lcd_reset, lcd_command, lcd_pixels };
    static uint16_t frame[ST7789_WIDTH * ST7789_HEIGHT];
    TEST_ASSERT_TRUE(ST7789_Init(&bus));
    bool column = false, row = false, inverted = false;
    for (size_t i = 0; i < s_command_count; ++i) {
        const uint8_t *p = s_params[i];
        if (s_commands[i] == 0x2A) {
            column = ((p[0] << 8) | p[1]) == 20 && ((p[2] << 8) | p[3]) == 299;
        } else if (s_commands[i] == 0x2B) {
            row = ((p[0] << 8) | p[1]) == 0 && ((p[2] << 8) | p[3]) == 239;
        } else if (s_commands[i] == 0x21) {
            inverted = true;
        }
    }
    TEST_ASSERT_TRUE(column && row && inverted);
    TEST_ASSERT_TRUE(ST7789_Flush(frame));
    TEST_ASSERT_EQUAL_HEX8(0x2C, s_commands[s_command_count - 1]);
    TEST_ASSERT_EQUAL_UINT(67200, s_pixel_count);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_dac_power_sequence); /* first: covers the uninitialised state */
    RUN_TEST(test_dac_power_down_requires_confirmation_before_stopping_asp);
    RUN_TEST(test_dac_44k_runs_from_the_crystal);
    RUN_TEST(test_dac_output_is_limited_for_headphones);
    RUN_TEST(test_dac_moves_between_rate_families);
    RUN_TEST(test_dac_missing_or_wrong_chip);
    RUN_TEST(test_dac_jack_state);
    RUN_TEST(test_volume_curve);
    RUN_TEST(test_codec_keeps_playing_and_keeps_volume_across_rates);
    RUN_TEST(test_wheel_setup_survives_the_window_protocol);
    RUN_TEST(test_wheel_reads_pads_in_board_order);
    RUN_TEST(test_wheel_reports_an_unexpected_reset);
    RUN_TEST(test_charger_limits);
    RUN_TEST(test_charger_status);
    RUN_TEST(test_charger_ship_mode_and_wrong_chip);
    RUN_TEST(test_gauge);
    RUN_TEST(test_display_window_is_centred_in_controller_memory);
    return UNITY_END();
}
