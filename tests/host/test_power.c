#include "fake_board.h"
#include "nuno/apple_wheel.h"
#include "nuno/board_config.h"
#include "nuno/power.h"
#include "nuno/sleep.h"
#include "nuno/standby.h"
#include "task.h"
#include "unity.h"

#include <setjmp.h>

static bool s_adc_available, s_adc_on;
static uint32_t s_channel, s_cc1, s_cc2;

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

/* Run the real standby loop, with each wait advancing to the next event. */
FakeBackup g_backup;
static jmp_buf s_restart, s_cut;
static unsigned s_waits, s_feeds;
static bool s_sleeping, s_notified, s_expect_cut;
static void (*s_edge)(uint8_t pin);
static void (*s_event)(uint32_t wait_ms);

void NVIC_SystemReset(void) { longjmp(s_restart, 1); }
void Board_WatchInputs(void (*edge)(uint8_t)) { s_edge = edge; }
void Board_FeedWatchdog(void) { ++s_feeds; }
void Sleep_Release(void) { s_sleeping = true; }
void Sleep_Hold(void) { s_sleeping = false; }
TaskHandle_t xTaskGetCurrentTaskHandle(void) { return &s_waits; }
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t *woken) {
    TEST_ASSERT_EQUAL_PTR(&s_waits, task);
    *woken = pdTRUE;
    s_notified = true;
}

uint32_t ulTaskNotifyTake(BaseType_t clear, uint32_t ticks) {
    TEST_ASSERT_TRUE(clear && s_sleeping);
    TEST_ASSERT_TRUE(ticks > 0u && ticks <= 60000u);
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_EN_1V8));
    TEST_ASSERT_TRUE(++s_waits <= 8u && s_feeds >= s_waits);
    if ((g_fake_charger[0x18] & 7u) == 2u) {
        TEST_ASSERT_TRUE_MESSAGE(s_expect_cut, "Unexpected battery disconnect");
        TEST_ASSERT_TRUE(Fake_GetPin(PLATFORM_PIN_USB_POWER_N));
        TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_WHEEL_POWER));
        longjmp(s_cut, 1);
    }
    TEST_ASSERT_NOT_NULL(s_event);
    s_event(ticks);
    if (!s_notified) {
        Fake_Wait(ticks);
        return 0u;
    }
    s_notified = false;
    return 1u;
}

static unsigned input_limit_ma(void) {
    unsigned reg = g_fake_charger[0x06] | (g_fake_charger[0x07] << 8);
    return ((reg >> 4) & 0xffu) * 20u;
}

void setUp(void) {
    AppleWheel_SetPower(false, 0u);
    Fake_Reset();
    s_sleeping = s_notified = s_expect_cut = false;
    s_event = NULL;
    s_waits = s_feeds = g_backup.BKP0R = 0u;
    g_fake_gauge[0x04] = 50;
    g_fake_gauge[0x02] = 0xAA; /* 3400 mV */
    s_adc_available = true;
    s_cc1 = s_cc2 = 0u;
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, false);
    TEST_ASSERT_TRUE(Power_Init());
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

void tearDown(void) {
    g_fake_charger_write_error = false;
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
    /* The periodic check also covers a missed edge. */
    g_fake_charger[0x06] = 0x00;
    g_fake_charger[0x07] = 0x0a;
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void test_high_current_requires_a_stable_advertisement(void) {
    s_cc2 = 1200u; /* about 970 mV */
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(true));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    TEST_ASSERT_EQUAL_UINT(20, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(1500, input_limit_ma());
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(true));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    s_adc_available = false;
    TEST_ASSERT_EQUAL_UINT(1000, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    s_adc_available = true;
    s_cc1 = 1200u;
    s_cc2 = 0u;
    TEST_ASSERT_EQUAL_UINT(20, Power_ServiceCharger(false));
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
    TEST_ASSERT_EQUAL_UINT(20, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(1500, input_limit_ma());

    g_fake_charger_write_error = true;
    TEST_ASSERT_EQUAL_UINT(100, Power_ServiceCharger(true));
    g_fake_charger_write_error = false;
    TEST_ASSERT_EQUAL_UINT(200, Power_ServiceCharger(false));
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void power_off(bool battery_empty) {
    if (setjmp(s_restart) == 0) {
        Power_Off(battery_empty);
    }
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_EN_1V8));
    TEST_ASSERT_FALSE(Fake_GetPin(PLATFORM_PIN_DAC_RESET_N));
    TEST_ASSERT_NOT_EQUAL(0, g_backup.BKP0R);
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    (void)Power_Init();
}

static void expect_disconnect(void) {
    s_expect_cut = true;
    if (setjmp(s_cut) == 0) {
        Standby_Wait();
        TEST_FAIL_MESSAGE("Low battery started the player");
    }
    s_expect_cut = false;
}

static void wake_with_usb(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(60000, wait_ms);
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, false);
    s_edge(PLATFORM_PIN_USB_POWER_N);
}

static void test_switching_off(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    s_event = wake_with_usb;
    Standby_Wait();
    TEST_ASSERT_EQUAL_UINT(1, s_waits);
    TEST_ASSERT_EQUAL_UINT(0, g_backup.BKP0R);
    TEST_ASSERT_EQUAL_HEX8(160, g_fake_gauge[0x14]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, g_fake_gauge[0x15]);
    TEST_ASSERT_EQUAL_HEX8(0x97, g_fake_gauge[0x0C]);
    TEST_ASSERT_EQUAL_HEX8(29, g_fake_gauge[0x0D]); /* and the alert is cleared */

    /* Already confirmed empty before reset, even if voltage recovered. */
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(true);
    expect_disconnect();
}

static void quick_reconnect(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(60000, wait_ms);
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
    if (s_waits == 1u) {
        /* Removal resets IINDPM, then a new cable is already present. */
        g_fake_charger[0x06] = 0;
        g_fake_charger[0x07] = 0x0a;
        s_edge(PLATFORM_PIN_USB_POWER_N);
        s_edge(PLATFORM_PIN_USB_POWER_N);
    } else {
        Fake_WheelSend(0x8000011Au); /* Center wakes even with USB connected */
        s_edge(0u);
    }
}

static void test_off_while_charging(void) {
    s_cc1 = 1200u;
    Power_ServiceCharger(true);
    Power_ServiceCharger(false);
    TEST_ASSERT_EQUAL_UINT(1500, input_limit_ma());
    power_off(false);
    s_cc1 = 400u;
    s_event = quick_reconnect;
    Standby_Wait();
    TEST_ASSERT_EQUAL_UINT(2, s_waits);
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void restore_charger(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(100, wait_ms);
    g_fake_charger_write_error = false;
    s_event = quick_reconnect;
}

static void test_charger_failure_while_off_gets_a_prompt_retry(void) {
    power_off(false);
    g_fake_charger_write_error = true;
    g_fake_charger[0x06] = 0;
    g_fake_charger[0x07] = 0x0a;
    s_event = restore_charger;
    Standby_Wait();
    TEST_ASSERT_EQUAL_UINT(2, s_waits);
    TEST_ASSERT_EQUAL_UINT(500, input_limit_ma());
}

static void test_cable_during_reset_revives_empty_player(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(true);
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, false);
    Standby_Wait();
    TEST_ASSERT_EQUAL_UINT(0, s_waits);
    TEST_ASSERT_EQUAL_HEX8(0, g_fake_charger[0x18] & 7u);
}

static void test_charge_below_three_percent_rounds_up_only_on_screen(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    g_fake_gauge[0x04] = 2;
    g_fake_gauge[0x05] = 0xE6; /* 2.90% */
    PowerStatus status = Power_Poll();
    TEST_ASSERT_EQUAL_UINT(3, status.battery_percent);
    TEST_ASSERT_FALSE(status.battery_empty);
    TEST_ASSERT_FALSE(Power_Poll().battery_empty);
    TEST_ASSERT_TRUE(Power_Poll().battery_empty);
    power_off(false); /* the charge alert was already cleared */
    expect_disconnect();
    TEST_ASSERT_EQUAL_UINT(1, s_waits);
}

static void low_alert(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(60000, wait_ms);
    g_fake_gauge[0x02] = 0x9F;
    g_fake_gauge[0x03] = 0xFF; /* one count below 3200 mV */
    s_edge(PLATFORM_PIN_BATTERY_LOW_N);
}

static void test_low_voltage_alert_skips_normal_startup(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    s_event = low_alert;
    expect_disconnect();
    TEST_ASSERT_EQUAL_UINT(2, s_waits);
}

static void restore_gauge(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(1000, wait_ms);
    g_fake_gauge_write_error = false;
    s_event = wake_with_usb;
}

static void test_failed_alert_setup_retries_before_long_sleep(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    g_fake_gauge_write_error = true;
    s_event = restore_gauge;
    Standby_Wait();
    TEST_ASSERT_EQUAL_UINT(2, s_waits);
    TEST_ASSERT_EQUAL_HEX8(29, g_fake_gauge[0x0D]);
}

static void press_button(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(1000, wait_ms);
    Fake_WheelSend(0x8000011Au);
    s_edge(PLATFORM_PIN_COUNT);
}

static void test_alert_write_failure_still_allows_a_healthy_cell_to_start(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    g_fake_gauge_write_error = true;
    s_event = press_button;
    Standby_Wait();
    TEST_ASSERT_EQUAL_UINT(1, s_waits);
}

static void drop_below_threshold_silently(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(60000, wait_ms);
    g_fake_gauge[0x04] = 2;
}

static void test_timer_catches_missed_battery_alert(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    s_event = drop_below_threshold_silently;
    expect_disconnect();
    TEST_ASSERT_EQUAL_UINT(2, s_waits);
}

static void retry_power(uint32_t wait_ms) {
    TEST_ASSERT_EQUAL_UINT(1000, wait_ms);
    g_fake_charger_write_error = false;
}

static void test_power_failures_do_not_leave_battery_unmonitored(void) {
    Fake_SetPin(PLATFORM_PIN_USB_POWER_N, true);
    power_off(false);
    g_fake_gauge_read_error = true;
    s_event = retry_power;
    expect_disconnect();
    TEST_ASSERT_EQUAL_UINT(3, s_waits);

    s_waits = 0u;
    g_fake_charger[0x18] = 0;
    power_off(true);
    g_fake_charger_write_error = true;
    expect_disconnect();
    TEST_ASSERT_EQUAL_UINT(2, s_waits);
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
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_reconnect_between_battery_polls_restores_default_limit);
    RUN_TEST(test_high_current_requires_a_stable_advertisement);
    RUN_TEST(test_retry_restores_cell_limits_before_raising_input);
    RUN_TEST(test_switching_off);
    RUN_TEST(test_off_while_charging);
    RUN_TEST(test_charger_failure_while_off_gets_a_prompt_retry);
    RUN_TEST(test_cable_during_reset_revives_empty_player);
    RUN_TEST(test_charge_below_three_percent_rounds_up_only_on_screen);
    RUN_TEST(test_low_voltage_alert_skips_normal_startup);
    RUN_TEST(test_failed_alert_setup_retries_before_long_sleep);
    RUN_TEST(test_alert_write_failure_still_allows_a_healthy_cell_to_start);
    RUN_TEST(test_timer_catches_missed_battery_alert);
    RUN_TEST(test_power_failures_do_not_leave_battery_unmonitored);
    RUN_TEST(test_what_ends_standby);
    return UNITY_END();
}
