#include "fake_board.h"
#include "nuno/apple_wheel.h"
#include "nuno/controls.h"
#include "unity.h"

#include "nuno/audio_codec.h"
#include "nuno/bq25622.h"
#include "nuno/cs43131.h"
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

/* --- Click Wheel ----------------------------------------------------- */

#define WHEEL(fields)  (0x8000001Au | (fields))
#define FINGER(where)  (0x40000000u | ((uint32_t)(where) << 16))

static uint32_t now(void) { return platform_get_time_ms(); }

/* Poll as the input task does, every 10 ms. */
static AppleWheelState poll_wheel(uint32_t ms) {
    for (uint32_t t = 0u; t < ms; t += 10u) {
        Fake_Wait(10u);
        while (AppleWheel_Update(now())) {}
    }
    return AppleWheel_GetState();
}

static void start_wheel(void) {
    AppleWheel_SetPower(false, now());
    AppleWheel_SetPower(true, now());
    TEST_ASSERT_TRUE(Fake_GetPin(PLATFORM_PIN_WHEEL_POWER));
    TEST_ASSERT_TRUE(Fake_GetPin(PLATFORM_PIN_WHEEL_CONFIG)); /* report changes only */
    TEST_ASSERT_FALSE(AppleWheel_IsQuiet());
    poll_wheel(100u);
    TEST_ASSERT_TRUE(AppleWheel_IsQuiet());
}

static void test_wheel_words(void) {
    static const struct { uint32_t bit; uint8_t control; } buttons[] = {
        { 0x0100u, CONTROL_CENTER }, { 0x0200u, CONTROL_NEXT }, { 0x0400u, CONTROL_PREV },
        { 0x0800u, CONTROL_PLAY }, { 0x1000u, CONTROL_MENU },
    };
    start_wheel();
    for (size_t i = 0; i < sizeof(buttons) / sizeof(buttons[0]); ++i) {
        Fake_WheelSend(WHEEL(buttons[i].bit));
        TEST_ASSERT_EQUAL_HEX8(buttons[i].control, poll_wheel(10u).buttons);
        TEST_ASSERT_FALSE(AppleWheel_IsQuiet());
        Fake_WheelSend(WHEEL(0u));
        TEST_ASSERT_EQUAL_HEX8(0, poll_wheel(10u).buttons);
    }
    Fake_WheelSend(WHEEL(FINGER(95u) | 0x1100u));
    AppleWheelState state = poll_wheel(10u);
    TEST_ASSERT_TRUE(state.touched);
    TEST_ASSERT_EQUAL(95, state.position);
    TEST_ASSERT_EQUAL_HEX8(CONTROL_MENU | CONTROL_CENTER, state.buttons);
    Fake_WheelSend(WHEEL(0u));
    state = poll_wheel(10u);
    TEST_ASSERT_FALSE(state.touched);
    TEST_ASSERT_EQUAL(95, state.position); /* kept */
    TEST_ASSERT_TRUE(AppleWheel_IsQuiet());
}

/* A press and its release between two polls are still two events. */
static void test_wheel_words_are_taken_one_at_a_time(void) {
    start_wheel();
    Fake_WheelSend(WHEEL(0x0800u));
    Fake_WheelSend(WHEEL(0u));
    TEST_ASSERT_TRUE(AppleWheel_Update(now()));
    TEST_ASSERT_EQUAL_HEX8(CONTROL_PLAY, AppleWheel_GetState().buttons);
    TEST_ASSERT_TRUE(AppleWheel_Update(now()));
    TEST_ASSERT_EQUAL_HEX8(0, AppleWheel_GetState().buttons);
    TEST_ASSERT_FALSE(AppleWheel_Update(now()));
}

static void test_wheel_waits_for_the_second_half_of_a_word(void) {
    start_wheel();
    uint32_t word = WHEEL(FINGER(42u) | 0x0200u);
    Fake_WheelSendBits(word, 16);
    TEST_ASSERT_FALSE(AppleWheel_Update(now()));
    TEST_ASSERT_FALSE(AppleWheel_IsQuiet());
    Fake_WheelSendBits(word >> 16, 16);
    AppleWheelState state = poll_wheel(10u);
    TEST_ASSERT_TRUE(state.confirmed && state.touched);
    TEST_ASSERT_EQUAL(42, state.position);
    TEST_ASSERT_EQUAL_HEX8(CONTROL_NEXT, state.buttons);
}

static void test_wheel_recovers_from_stray_clock_edges(void) {
    for (int stray = 1; stray < 32; ++stray) {
        start_wheel();
        Fake_WheelSendBits(0u, stray);
        /* The first word is lost and may leave a finger or button behind; after
         * that the wheel is understood again. */
        Fake_WheelSend(WHEEL(FINGER(10u)));
        poll_wheel(20u);
        Fake_WheelSend(WHEEL(FINGER(20u)));
        AppleWheelState state = poll_wheel(20u);
        TEST_ASSERT_TRUE_MESSAGE(state.touched && state.position == 20u, "still misread");
        TEST_ASSERT_EQUAL_HEX8(0, state.buttons);
    }
}

/* Otherwise Play would seem to be held down, which switches the player off. */
static void test_wheel_lets_go_when_a_release_may_be_lost(void) {
    start_wheel();
    Fake_WheelSend(WHEEL(0x0800u));
    TEST_ASSERT_EQUAL_HEX8(CONTROL_PLAY, poll_wheel(1000u).buttons); /* just held */
    Fake_WheelSend(0x12345678u);
    TEST_ASSERT_EQUAL_HEX8(CONTROL_PLAY, poll_wheel(100u).buttons);
    TEST_ASSERT_FALSE(AppleWheel_IsQuiet());
    TEST_ASSERT_EQUAL_HEX8(0, poll_wheel(300u).buttons);
    TEST_ASSERT_TRUE(AppleWheel_IsQuiet());

    Fake_WheelSend(WHEEL(0x0800u));
    Fake_WheelSend(0x12345678u);
    poll_wheel(100u);
    Fake_WheelSend(WHEEL(FINGER(48u) | 0x0800u)); /* no, still down */
    TEST_ASSERT_EQUAL_HEX8(CONTROL_PLAY, poll_wheel(1000u).buttons);
}

static void test_wheel_ignores_what_is_not_a_state(void) {
    static const uint32_t words[] = {
        0xFFFFFFFFu, 0x8000003Au | 0x1F00u, 0xAAAAAAAAu, 0x55555555u, 0u,
        WHEEL(FINGER(96u)), WHEEL(FINGER(127u) | 0x0100u), 0x0000011Au,
    };
    for (size_t i = 0; i < sizeof(words) / sizeof(words[0]); ++i) {
        start_wheel();
        Fake_WheelSend(words[i]);
        AppleWheelState state = poll_wheel(20u);
        TEST_ASSERT_EQUAL_HEX8(0, state.buttons);
        TEST_ASSERT_FALSE(state.touched);
    }
}

static void test_wheel_a_still_finger_does_not_keep_the_player_awake(void) {
    start_wheel();
    Fake_WheelSend(WHEEL(FINGER(30u)));
    TEST_ASSERT_TRUE(poll_wheel(1000u).touched);
    TEST_ASSERT_FALSE(AppleWheel_IsQuiet());
    TEST_ASSERT_FALSE(poll_wheel(1500u).touched);
    TEST_ASSERT_TRUE(AppleWheel_IsQuiet());
}

static void test_wheel_without_power_is_silent(void) {
    start_wheel();
    Fake_WheelSend(WHEEL(FINGER(30u) | 0x0800u));
    poll_wheel(10u);
    AppleWheel_SetPower(false, now());
    TEST_ASSERT_EQUAL_HEX8(0, AppleWheel_GetState().buttons);
    TEST_ASSERT_FALSE(AppleWheel_GetState().touched);
    TEST_ASSERT_TRUE(AppleWheel_IsQuiet());
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_WHEEL_POWER));
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_WHEEL_CONFIG)); /* feeds nothing into it */
    poll_wheel(1000u); /* and nobody listens to it, or the fake complains */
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
    MAX17048_Sample sample;
    TEST_ASSERT_TRUE(MAX17048_Init());
    TEST_ASSERT_EQUAL_HEX8(0x7C, g_fake_gauge[0x18]);
    g_fake_gauge[0x02] = 0xD0; /* 0xD000 * 78.125 uV = 4160 mV */
    g_fake_gauge[0x04] = 55;
    g_fake_gauge[0x05] = 0x80;
    TEST_ASSERT_TRUE(MAX17048_Read(&sample));
    TEST_ASSERT_EQUAL_UINT8(56, MAX17048_Percent(&sample));
    TEST_ASSERT_FALSE(MAX17048_IsLow(&sample, 3, 4160));
    TEST_ASSERT_TRUE(MAX17048_IsLow(&sample, 3, 4161));
    g_fake_gauge[0x04] = 103; /* reads past 100 just after a full charge */
    TEST_ASSERT_TRUE(MAX17048_Read(&sample));
    TEST_ASSERT_EQUAL_UINT8(100, MAX17048_Percent(&sample));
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
    RUN_TEST(test_wheel_words);
    RUN_TEST(test_wheel_words_are_taken_one_at_a_time);
    RUN_TEST(test_wheel_waits_for_the_second_half_of_a_word);
    RUN_TEST(test_wheel_recovers_from_stray_clock_edges);
    RUN_TEST(test_wheel_lets_go_when_a_release_may_be_lost);
    RUN_TEST(test_wheel_ignores_what_is_not_a_state);
    RUN_TEST(test_wheel_a_still_finger_does_not_keep_the_player_awake);
    RUN_TEST(test_wheel_without_power_is_silent);
    RUN_TEST(test_charger_limits);
    RUN_TEST(test_charger_status);
    RUN_TEST(test_charger_ship_mode_and_wrong_chip);
    RUN_TEST(test_gauge);
    RUN_TEST(test_display_window_is_centred_in_controller_memory);
    return UNITY_END();
}
