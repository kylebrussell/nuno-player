#include "nuno/power.h"

#include "nuno/board_config.h"
#include "nuno/bq25622.h"
#include "nuno/max17048.h"
#include "nuno/platform.h"
#include "nuno/standby.h"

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
#define CC_MONITOR_MS     20u  /* follow a reduced offer within tSinkAdj (60 ms) */

static ADC_HandleTypeDef s_adc;
static bool s_adc_ready = false;
static bool s_charger_ready = false;
static uint16_t s_input_ma;
static uint8_t s_empty_readings = 0u;
static uint8_t s_failed_reads;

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

bool Power_RestoreDefaultInput(void) {
    s_input_ma = BQ25622_DEFAULT_INPUT_MA;
    s_charger_ready = s_charger_ready ? BQ25622_SetInputLimit(s_input_ma) : BQ25622_Init();
    return s_charger_ready;
}

uint32_t Power_ServiceCharger(bool power_changed) {
    /* Removing VBUS resets IINDPM, even if we never sampled the unplugged
     * state. Restore 500 mA on either edge and after any failed write.
     * Init also sets the cell limits before we allow a higher input. */
    bool usb = usb_present();
    if (power_changed || !usb || !s_charger_ready) {
        (void)Power_RestoreDefaultInput();
        if (s_adc_ready && HAL_ADC_DeInit(&s_adc) == HAL_OK) {
            s_adc_ready = false;
        }
        if (!s_charger_ready) {
            return CHARGER_RETRY_MS;
        }
        return usb ? CC_SETTLE_MS : 0u;
    }
    if (!s_adc_ready) {
        s_adc_ready = init_adc();
    }
    uint16_t limit = source_limit();
    /* Refresh the default even if a brief loss of VBUS went unnoticed.
     * Only skip redundant writes during the faster high-current checks. */
    if (limit != s_input_ma || limit == BQ25622_DEFAULT_INPUT_MA) {
        s_charger_ready = BQ25622_SetInputLimit(limit);
        if (!s_charger_ready) {
            return limit == BQ25622_DEFAULT_INPUT_MA ? CC_MONITOR_MS : CHARGER_RETRY_MS;
        }
        s_input_ma = limit;
    }
    return limit == CC_HIGH_LIMIT ? CC_MONITOR_MS : CHARGER_POLL_MS;
}

bool Power_Init(void) {
    s_empty_readings = 0u;
    s_failed_reads = 0u;
    s_input_ma = BQ25622_DEFAULT_INPUT_MA;
    s_charger_ready = BQ25622_Init();
    bool gauge_ok = MAX17048_Init();
    return s_charger_ready && gauge_ok;
}

PowerStatus Power_Poll(void) {
    PowerStatus status = { .usb = usb_present() };

    MAX17048_Sample sample;
    status.battery_known = MAX17048_Read(&sample);
    if (status.battery_known) {
        status.battery_percent = MAX17048_Percent(&sample);
    }

    /* One low reading can be a dip under load. */
    bool low = status.battery_known && !status.usb &&
               MAX17048_IsLow(&sample, EMPTY_PERCENT, EMPTY_MILLIVOLTS);
    s_empty_readings = low ? (uint8_t)(s_empty_readings + 1u) : 0u;
    status.battery_empty = s_empty_readings >= EMPTY_READINGS;
    if (status.battery_empty) {
        s_empty_readings = EMPTY_READINGS;
    }
    return status;
}

PowerStandbyStatus Power_CheckStandby(void) {
    if (usb_present()) {
        /* Leave a latched alert alone while charging. Unplugging will wake
         * us to check the cell before going back to sleep. */
        s_failed_reads = 0u;
        return POWER_STANDBY_READY;
    }
    /* ATHD only trips on a falling crossing. Sample after clearing ALRT so
     * even a crossing during those writes cannot leave us asleep below 3%. */
    bool armed = MAX17048_SetLowAlert(EMPTY_PERCENT, EMPTY_MILLIVOLTS);
    MAX17048_Sample sample;
    if (!MAX17048_Read(&sample)) {
        /* Do not drain an unmonitored battery indefinitely. */
        if (++s_failed_reads >= EMPTY_READINGS) {
            return POWER_STANDBY_EMPTY;
        }
        return POWER_STANDBY_RETRY;
    }
    s_failed_reads = 0u;
    if (MAX17048_IsLow(&sample, EMPTY_PERCENT, EMPTY_MILLIVOLTS) && !usb_present()) {
        return POWER_STANDBY_EMPTY;
    }
    return armed ? POWER_STANDBY_READY : POWER_STANDBY_POLL;
}

void Power_Off(bool battery_empty) {
    /* The DAC must be in reset before its supplies go away. */
    platform_gpio_write(PLATFORM_PIN_DAC_RESET_N, false);
    HAL_PWREx_DisableVddIO2();
    platform_gpio_write(PLATFORM_PIN_EN_1V8, false);

    /* Drop a previously negotiated limit before resetting. The charger task
     * owns its cached state until reset, so do not update that state here. */
    (void)BQ25622_SetInputLimit(BQ25622_DEFAULT_INPUT_MA);
    Standby_Enter(battery_empty);
}
