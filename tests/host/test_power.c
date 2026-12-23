#include "fake_board.h"
#include "nuno/board_config.h"
#include "nuno/power.h"
#include "nuno/screen.h"
#include "nuno/standby.h"
#include "unity.h"

#include <setjmp.h>

static bool s_adc_available, s_adc_on;
static uint32_t s_channel, s_cc1, s_cc2;

void Screen_SetPower(bool on) { (void)on; }

int HAL_ADC_Init(ADC_HandleTypeDef *adc) {
    (void)adc;
    s_adc_on = s_adc_available;
    return s_adc_on ? HAL_OK : HAL_ERROR;
}

int HAL_ADC_DeInit(ADC_HandleTypeDef *adc) {
    (void)adc;
    s_adc_on = false;
    return HAL_OK;
}

int HAL_ADC_ConfigChannel(ADC_HandleTypeDef *adc, ADC_ChannelConfTypeDef *config) {
    (void)adc;
    s_channel = config->Channel;
    return s_adc_on ? HAL_OK : HAL_ERROR;
}

uint32_t HAL_ADC_GetValue(ADC_HandleTypeDef *adc) {
    (void)adc;
    return s_channel == ADC_CHANNEL_3 ? s_cc1 : s_cc2;
}

static jmp_buf s_standby;
void Standby_Enter(void) { longjmp(s_standby, 1); }

static unsigned input_limit_ma(void) {
    unsigned reg = g_fake_charger[0x06] | (g_fake_charger[0x07] << 8);
    return ((reg >> 4) & 0xffu) * 20u;
}

void setUp(void) {
    Fake_Reset();
    s_adc_available = true;
    s_cc1 = s_cc2 = 0u;
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, false);
    TEST_ASSERT_TRUE(Power_Init());
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

void tearDown(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    TEST_ASSERT_EQUAL_UINT(0, Power_ServiceCharger(true));
    TEST_ASSERT_FALSE(s_adc_on);
}

static void test_reconnect_between_battery_polls_restores_default_limit(void) {
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(true));
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    /* The charger resets IINDPM to 3.2 A. Both PG edges can be pending
     * together when the charger task runs, with USB already present again. */
    g_fake_charger[0x06] = 0x00;
    g_fake_charger[0x07] = 0x0a;
    TEST_ASSERT_EQUAL_UINT(3200, input_limit_ma());
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(true));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    TEST_ASSERT_FALSE(s_adc_on);
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void test_high_current_requires_a_stable_advertisement(void) {
    s_cc2 = 1200u; /* about 970 mV */
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(true));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(1500, input_limit_ma());
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(true));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    s_adc_available = false;
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    s_adc_available = true;
    s_cc1 = 1200u;
    s_cc2 = 0u;
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(1500, input_limit_ma());
    s_cc1 = 400u; /* source reduces its offer without an unplug */
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void test_retry_restores_cell_limits_before_raising_input(void) {
    Fake_Reset();
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, false);
    s_cc1 = 1200u;
    g_fake_charger_write_error = true;
    TEST_ASSERT_FALSE(Power_Init());
    TEST_ASSERT_EQUAL_UINT(100, Power_ServiceCharger(true));
    g_fake_charger_write_error = false;
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    unsigned charge = g_fake_charger[0x02] | (g_fake_charger[0x03] << 8);
    TEST_ASSERT_EQUAL_UINT(800, ((charge >> 6) & 0x3fu) * 80u);
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(1500, input_limit_ma());

    g_fake_charger_write_error = true;
    TEST_ASSERT_EQUAL_UINT(100, Power_ServiceCharger(true));
    g_fake_charger_write_error = false;
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void power_off(bool battery_empty) {
    if (setjmp(s_standby) == 0) {
        Power_Off(battery_empty);
    }
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_EN_1V8));
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_DAC_RESET_N));
}

static void test_switching_off(void) {
    /* Normally the battery stays connected, or the wheel could not switch the
     * player on again, and the gauge watches it: 3 %, 3.2 V. */
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    TEST_ASSERT_EQUAL_HEX8(0, g_fake_charger[0x18] & 0x07u);
    TEST_ASSERT_EQUAL_HEX8(160, g_fake_gauge[0x14]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, g_fake_gauge[0x15]);
    TEST_ASSERT_EQUAL_HEX8(0x97, g_fake_gauge[0x0C]);
    TEST_ASSERT_EQUAL_HEX8(29, g_fake_gauge[0x0D]); /* and the alert is cleared */

    /* An empty one is cut off, unless there is a cable to charge it. */
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, false);
    power_off(true);
    TEST_ASSERT_EQUAL_HEX8(0, g_fake_charger[0x18] & 0x07u);
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(true);
    TEST_ASSERT_EQUAL_HEX8(0x02, g_fake_charger[0x18] & 0x07u);
}

static bool starts(Standby *standby, StandbyInput input) {
    return Standby_ShouldStart(standby, &input);
}

static void test_what_ends_standby(void) {
    Standby standby;
    StandbyInput idle = { 0 }, held = { .hold = true }, charging = { .usb = true };

    Standby_Init(&standby, &idle);
    TEST_ASSERT_FALSE(starts(&standby, idle));
    TEST_ASSERT_TRUE(starts(&standby, (StandbyInput){ .buttons = 1u }));

    /* The hold switch: sliding it on does nothing, off switches the player on. */
    TEST_ASSERT_FALSE(starts(&standby, held));
    TEST_ASSERT_FALSE(starts(&standby, (StandbyInput){ .hold = true, .buttons = 1u }));
    TEST_ASSERT_TRUE(starts(&standby, idle));

    /* Plugging in, but not pulling out, nor a cable that was there before. */
    Standby_Init(&standby, &charging);
    TEST_ASSERT_FALSE(starts(&standby, charging));
    TEST_ASSERT_FALSE(starts(&standby, idle));
    TEST_ASSERT_TRUE(starts(&standby, charging));

    /* A flat battery has to be disconnected, but not while it charges. */
    TEST_ASSERT_FALSE(starts(&standby, (StandbyInput){ .usb = true, .battery_low = true }));
    TEST_ASSERT_TRUE(starts(&standby, (StandbyInput){ .hold = true, .battery_low = true }));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_reconnect_between_battery_polls_restores_default_limit);
    RUN_TEST(test_high_current_requires_a_stable_advertisement);
    RUN_TEST(test_retry_restores_cell_limits_before_raising_input);
    RUN_TEST(test_switching_off);
    RUN_TEST(test_what_ends_standby);
    return UNITY_END();
}
