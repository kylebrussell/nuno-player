#include "nuno/power.h"

#include "nuno/board_config.h"
#include "nuno/bq25622.h"
#include "nuno/max17048.h"
#include "nuno/platform.h"
#include "nuno/screen.h"

/* Stop well before the cell's protection circuit would cut in. */
#define EMPTY_PERCENT    3u
#define EMPTY_MILLIVOLTS 3200u
#define EMPTY_READINGS   3u

/* USB-C sources advertise their current as a voltage across our 5.1k pull-down
 * (USB Type-C table 4-36). Without an advertisement assume a plain USB port. */
#define CC_1A5_MILLIVOLTS 660u
#define CC_HIGH_LIMIT     1500u
#define CC_SETTLE_MS      200u
#define CHARGER_RETRY_MS  100u
#define CHARGER_POLL_MS   1000u

static ADC_HandleTypeDef s_adc;
static bool s_adc_ready = false;
static bool s_charger_ready = false;
static uint8_t s_empty_readings = 0u;

static bool init_adc(void) {
    HAL_PWREx_EnableVddA();
    __HAL_RCC_ADC12_CLK_ENABLE();
    Board_PinAlternate(BOARD_PIN_USB_CC1, 0u, GPIO_MODE_ANALOG, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
    Board_PinAlternate(BOARD_PIN_USB_CC2, 0u, GPIO_MODE_ANALOG, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);

    s_adc.Instance = ADC1;
    s_adc.Init.ClockPrescaler = ADC_CLOCK_ASYNC_DIV1;
    s_adc.Init.Resolution = ADC_RESOLUTION_12B;
    s_adc.Init.GainCompensation = 0u;
    s_adc.Init.ScanConvMode = ADC_SCAN_DISABLE;
    s_adc.Init.DataAlign = ADC_DATAALIGN_RIGHT;
    s_adc.Init.EOCSelection = ADC_EOC_SINGLE_CONV;
    s_adc.Init.LowPowerAutoWait = DISABLE;
    s_adc.Init.ContinuousConvMode = DISABLE;
    s_adc.Init.NbrOfConversion = 1u;
    s_adc.Init.DiscontinuousConvMode = DISABLE;
    s_adc.Init.ExternalTrigConv = ADC_SOFTWARE_START;
    s_adc.Init.ExternalTrigConvEdge = ADC_EXTERNALTRIGCONVEDGE_NONE;
    s_adc.Init.ConversionDataManagement = ADC_CONVERSIONDATA_DR;
    s_adc.Init.DMAContinuousRequests = DISABLE;
    s_adc.Init.Overrun = ADC_OVR_DATA_OVERWRITTEN;
    s_adc.Init.LeftBitShift = ADC_LEFTBITSHIFT_NONE;
    s_adc.Init.OversamplingMode = DISABLE;
    s_adc.Init.TriggerFrequencyMode = ADC_TRIGGER_FREQ_LOW;
    return HAL_ADC_Init(&s_adc) == HAL_OK &&
           HAL_ADCEx_Calibration_Start(&s_adc, ADC_CALIB_OFFSET, ADC_SINGLE_ENDED) == HAL_OK;
}

static uint32_t read_millivolts(uint32_t channel) {
    ADC_ChannelConfTypeDef config = {0};
    config.Channel = channel;
    config.Rank = ADC_REGULAR_RANK_1;
    config.SamplingTime = ADC_SAMPLETIME_391CYCLES;
    config.SingleDiff = ADC_SINGLE_ENDED;
    config.OffsetNumber = ADC_OFFSET_NONE;

    uint32_t raw = 0u;
    if (HAL_ADC_ConfigChannel(&s_adc, &config) == HAL_OK &&
        HAL_ADC_Start(&s_adc) == HAL_OK) {
        if (HAL_ADC_PollForConversion(&s_adc, 5u) == HAL_OK) {
            raw = HAL_ADC_GetValue(&s_adc);
        }
        (void)HAL_ADC_Stop(&s_adc);
    }
    return raw * VDD_VALUE / 4095u;
}

/* Only the CC line the plug connects carries a voltage; the other reads 0. */
static uint16_t source_limit(void) {
    if (!s_adc_ready) {
        return BQ25622_DEFAULT_INPUT_MA;
    }
    uint32_t cc1 = read_millivolts(ADC_CHANNEL_3);
    uint32_t cc2 = read_millivolts(ADC_CHANNEL_4);
    uint32_t cc = (cc1 > cc2) ? cc1 : cc2;
    return (cc >= CC_1A5_MILLIVOLTS) ? CC_HIGH_LIMIT : BQ25622_DEFAULT_INPUT_MA;
}

static bool usb_present(void) {
    return !platform_gpio_read(PLATFORM_PIN_USB_POWER_N);
}

uint32_t Power_ServiceCharger(bool power_changed) {
    /* Removing VBUS resets IINDPM, even if we never sampled the unplugged
     * state. Restore 500 mA on either edge and after any failed write.
     * Init also sets the cell limits before we allow a higher input. */
    bool usb = usb_present();
    if (power_changed || !usb || !s_charger_ready) {
        s_charger_ready = s_charger_ready ? BQ25622_SetInputLimit(BQ25622_DEFAULT_INPUT_MA)
                                          : BQ25622_Init();
        if (s_adc_ready && HAL_ADC_DeInit(&s_adc) == HAL_OK) {
            s_adc_ready = false;
        }
        if (!usb) {
            return 0u;
        }
        return s_charger_ready ? CC_SETTLE_MS : CHARGER_RETRY_MS;
    }
    if (!s_adc_ready) {
        s_adc_ready = init_adc();
    }
    s_charger_ready = BQ25622_SetInputLimit(source_limit());
    return s_charger_ready ? CHARGER_POLL_MS : CHARGER_RETRY_MS;
}

bool Power_Init(void) {
    s_charger_ready = BQ25622_Init();
    bool gauge_ok = MAX17048_Init();
    return s_charger_ready && gauge_ok;
}

PowerStatus Power_Poll(void) {
    PowerStatus status = { .usb = usb_present() };

    uint16_t millivolts = 0u;
    status.battery_known = MAX17048_ReadPercent(&status.battery_percent) &&
                           MAX17048_ReadMillivolts(&millivolts);

    /* One low reading can be a dip under load. */
    bool low = status.battery_known && !status.usb &&
               (status.battery_percent < EMPTY_PERCENT || millivolts < EMPTY_MILLIVOLTS);
    s_empty_readings = low ? (uint8_t)(s_empty_readings + 1u) : 0u;
    status.battery_empty = s_empty_readings >= EMPTY_READINGS;
    if (status.battery_empty) {
        s_empty_readings = EMPTY_READINGS;
    }
    return status;
}

static bool play_pressed(void) {
    return !platform_gpio_read(PLATFORM_PIN_BTN_PLAY_N);
}

void Power_Off(void) {
    Screen_SetPower(false);

    /* The DAC must be in reset before its supplies go away. */
    platform_gpio_write(PLATFORM_PIN_DAC_RESET_N, false);
    HAL_PWREx_DisableVddIO2();
    platform_gpio_write(PLATFORM_PIN_EN_1V8, false);

    /* Play is wired to the charger's wake input: cutting the battery with it
     * still held would switch the player straight back on. */
    while (play_pressed()) {
        platform_delay_ms(10u);
    }
    platform_delay_ms(50u);

    for (;;) {
        if (!usb_present()) {
            (void)BQ25622_EnterShipMode();
        }
        /* On battery the supply disappears during this wait. */
        for (int i = 0; i < 50; ++i) {
            if (play_pressed()) {
                NVIC_SystemReset();
            }
            platform_delay_ms(20u);
        }
    }
}
