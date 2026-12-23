#ifndef NUNO_BOARD_CONFIG_H
#define NUNO_BOARD_CONFIG_H

#include <stdint.h>

/* The backup register survives a restart into standby. */
typedef struct { uint32_t BKP0R; } FakeBackup;
extern FakeBackup g_backup;
#define TAMP (&g_backup)
#define HAL_PWR_EnableBkUpAccess() ((void)0)
#define __HAL_RCC_RTCAPB_CLK_ENABLE() ((void)0)
#define __DSB() ((void)0)
void NVIC_SystemReset(void) __attribute__((noreturn));
void Board_WatchInputs(void (*edge)(uint8_t input));
void Board_FeedWatchdog(void);

/* ADC and converter power for the charger tests. */
typedef struct {
    uint32_t Instance;
    struct {
        uint32_t ClockPrescaler, Resolution, GainCompensation, ScanConvMode, DataAlign;
        uint32_t EOCSelection, LowPowerAutoWait, ContinuousConvMode, NbrOfConversion;
        uint32_t DiscontinuousConvMode, ExternalTrigConv, ExternalTrigConvEdge;
        uint32_t ConversionDataManagement, DMAContinuousRequests, Overrun;
        uint32_t LeftBitShift, OversamplingMode, TriggerFrequencyMode;
    } Init;
} ADC_HandleTypeDef;
typedef struct {
    uint32_t Channel, Rank, SamplingTime, SingleDiff, OffsetNumber;
} ADC_ChannelConfTypeDef;

enum {
    HAL_OK, HAL_ERROR, ADC1, ADC_CLOCK_ASYNC_DIV1, ADC_RESOLUTION_12B,
    ADC_SCAN_DISABLE, ADC_DATAALIGN_RIGHT, ADC_EOC_SINGLE_CONV, DISABLE,
    ADC_SOFTWARE_START, ADC_EXTERNALTRIGCONVEDGE_NONE, ADC_CONVERSIONDATA_DR,
    ADC_OVR_DATA_OVERWRITTEN, ADC_LEFTBITSHIFT_NONE, ADC_TRIGGER_FREQ_LOW,
    ADC_REGULAR_RANK_1, ADC_SAMPLETIME_391CYCLES, ADC_SINGLE_ENDED, ADC_OFFSET_NONE
};
#define VDD_VALUE 3300u
#define ADC_CHANNEL_3 3u
#define ADC_CHANNEL_4 4u
#define HAL_PWREx_EnableVddA()         ((void)0)
#define HAL_PWREx_DisableVddIO2()      ((void)0)
#define __HAL_RCC_ADC12_CLK_ENABLE()   ((void)0)
#define Board_PinAlternate(...)        ((void)0)
#define HAL_ADCEx_Calibration_Start(...) HAL_OK
#define HAL_ADC_Start(adc)             HAL_OK
#define HAL_ADC_Stop(adc)              HAL_OK
#define HAL_ADC_PollForConversion(adc, timeout) HAL_OK
int HAL_ADC_Init(ADC_HandleTypeDef *adc);
int HAL_ADC_DeInit(ADC_HandleTypeDef *adc);
int HAL_ADC_ConfigChannel(ADC_HandleTypeDef *adc, ADC_ChannelConfTypeDef *config);
uint32_t HAL_ADC_GetValue(ADC_HandleTypeDef *adc);

#endif
