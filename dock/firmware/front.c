#include "front.h"

#include "cradle.h"
#include "pins.h"

#include "nuno/board_config.h" /* the watchdog, shared with the player */

#include "FreeRTOS.h"
#include "task.h"

#include <stdatomic.h>
#include <string.h>

#define STEP_MS          10u
#define LIGHTS_EVERY     3u     /* steps */
#define POWER_EVERY      50u
#define STUCK_MS         90000u /* longer than any single wait for a drive */
#define FAULT_STEPS      20u    /* starting a motor is not a short circuit */
#define FAULT_REST_MS    5000u

void Pin_Setup(GPIO_TypeDef *port, uint32_t pin, uint32_t mode, uint32_t pull, uint32_t speed, uint32_t function) {
    GPIO_InitTypeDef init = { .Pin = pin, .Mode = mode, .Pull = pull, .Speed = speed, .Alternate = function };
    HAL_GPIO_Init(port, &init);
}

static void output(GPIO_TypeDef *port, uint32_t pin) {
    HAL_GPIO_WritePin(port, (uint16_t)pin, GPIO_PIN_RESET);
    Pin_Setup(port, pin, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
}

static bool is_low(GPIO_TypeDef *port, uint32_t pin) {
    return HAL_GPIO_ReadPin(port, (uint16_t)pin) == GPIO_PIN_RESET;
}

static uint32_t now_ms(void) {
    return xTaskGetTickCount();
}

/* --- Measuring -------------------------------------------------------- */

static ADC_HandleTypeDef s_adc;

static bool start_adc(void) {
    HAL_PWREx_EnableVddA();
    __HAL_RCC_ADC12_CLK_ENABLE();
    Pin_Setup(PIN_VIN_SENSE, GPIO_MODE_ANALOG, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    Pin_Setup(PIN_CC_SENSE, GPIO_MODE_ANALOG, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    s_adc.Instance = ADC1;
    s_adc.Init.ClockPrescaler = ADC_CLOCK_ASYNC_DIV1;
    s_adc.Init.Resolution = ADC_RESOLUTION_12B;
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
    ADC_ChannelConfTypeDef config = {
        .Channel = channel,
        .Rank = ADC_REGULAR_RANK_1,
        .SamplingTime = ADC_SAMPLETIME_391CYCLES,
        .SingleDiff = ADC_SINGLE_ENDED,
        .OffsetNumber = ADC_OFFSET_NONE,
    };
    uint32_t raw = 0u;
    if (HAL_ADC_ConfigChannel(&s_adc, &config) == HAL_OK && HAL_ADC_Start(&s_adc) == HAL_OK) {
        if (HAL_ADC_PollForConversion(&s_adc, 5u) == HAL_OK) {
            raw = HAL_ADC_GetValue(&s_adc);
        }
        (void)HAL_ADC_Stop(&s_adc);
    }
    return raw * VDD_VALUE / 4095u;
}

/* --- What the charger gives ------------------------------------------- */

#define HUSB238_ADDRESS   0x08u
#define I2C_TIMING_400KHZ 0x10320309u /* from the 16 MHz HSI, as in the player */
#define ENOUGH_MW         13000u      /* a drive spinning up, a player charging slowly, and this board */

static I2C_HandleTypeDef s_i2c;
static Cradle s_cradle;

static bool start_i2c(void) {
    __HAL_RCC_I2C1_CLK_ENABLE();
    __HAL_RCC_I2C1_FORCE_RESET();
    __HAL_RCC_I2C1_RELEASE_RESET();
    Pin_Setup(PIN_SCL, GPIO_MODE_AF_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, GPIO_AF4_I2C1);
    Pin_Setup(PIN_SDA, GPIO_MODE_AF_OD, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, GPIO_AF4_I2C1);
    s_i2c.Instance = I2C1;
    s_i2c.State = HAL_I2C_STATE_RESET;
    s_i2c.Init.Timing = I2C_TIMING_400KHZ;
    s_i2c.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    s_i2c.Init.DualAddressMode = I2C_DUALADDRESS_DISABLE;
    s_i2c.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    s_i2c.Init.NoStretchMode = I2C_NOSTRETCH_DISABLE;
    return HAL_I2C_Init(&s_i2c) == HAL_OK;
}

/* 0 if the power chip does not know, or does not answer. */
static uint32_t offered_milliwatts(void) {
    static const uint8_t volts[8] = { 0, 5, 9, 12, 15, 18, 20, 0 };
    static const uint16_t contract[16] = { 500, 700, 1000, 1250, 1500, 1750, 2000, 2250, 2500, 2750, 3000, 3250, 3500, 4000, 4500, 5000 };
    static const uint16_t plain[4] = { 500, 1500, 2400, 3000 }; /* USB-C without a contract */
    uint8_t status[2];
    if (HAL_I2C_Mem_Read(&s_i2c, HUSB238_ADDRESS << 1, 0x00u, I2C_MEMADD_SIZE_8BIT, status, 2u, 20u) != HAL_OK) {
        (void)start_i2c();
        return 0u;
    }
    uint8_t volt = volts[(status[0] >> 4) & 7u];
    return volt != 0u ? volt * (uint32_t)contract[status[0] & 15u] : 5u * (uint32_t)plain[status[1] & 3u];
}

static void check_power(void) {
    uint32_t offered = offered_milliwatts();
    uint32_t input = read_millivolts(ADC_CHANNEL_5) * 1169u / 169u; /* 100k over 16.9k */
    /* An unknown chip may still have got 9 V. If the 5 V rail sags, believe that. */
    bool enough = (offered != 0u ? offered >= ENOUGH_MW : input > 8000u) && !is_low(PIN_PG_5V);
    Cradle_Supply(&s_cradle, enough);
}

bool Front_WeakPower(void) {
    return !atomic_load(&s_cradle.enough_power);
}

/* --- The two switched outputs ----------------------------------------- */

typedef struct {
    GPIO_TypeDef *port;
    uint32_t pin;
    GPIO_TypeDef *fault_port;
    uint32_t fault_pin;
    atomic_bool wanted;
    atomic_bool resting;   /* after a short circuit */
    uint8_t faults;
    uint32_t rest_from;
} Outlet;

static Outlet s_drive, s_player;
static bool s_fast_wanted, s_fast_offered; /* guarded by the same critical section as apply() */

/* Through a resistor each: 36k alone offers the USB default, with 18k beside it 1.5 A. */
static void advertise_fast(bool on) {
    HAL_GPIO_WritePin(PIN_CC_1A5, GPIO_PIN_SET);
    Pin_Setup(PIN_CC_1A5, on ? GPIO_MODE_OUTPUT_PP : GPIO_MODE_ANALOG, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    s_fast_offered = on;
}

static void apply(Outlet *outlet) {
    /* Gate both the session's requests and the front task's periodic writes.
     * A CD read may keep the session busy long after the player has left. */
    bool wanted = atomic_load(&outlet->wanted), resting = atomic_load(&outlet->resting);
    bool on = outlet == &s_player ? Cradle_Power(&s_cradle, wanted, resting) : wanted && !resting;
    if (outlet == &s_player) {
        bool fast = on && s_fast_wanted && !Front_WeakPower();
        if (fast != s_fast_offered) {
            advertise_fast(fast);
        }
    }
    HAL_GPIO_WritePin(outlet->port, (uint16_t)outlet->pin, on ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

static void want(Outlet *outlet, bool on) {
    taskENTER_CRITICAL();
    atomic_store(&outlet->wanted, on);
    apply(outlet);
    taskEXIT_CRITICAL();
}

static void watch(Outlet *outlet) {
    if (atomic_load(&outlet->resting)) {
        if (now_ms() - outlet->rest_from >= FAULT_REST_MS) {
            atomic_store(&outlet->resting, false);
        }
    } else {
        outlet->faults = is_low(outlet->fault_port, outlet->fault_pin) ? (uint8_t)(outlet->faults + 1u) : 0u;
        if (outlet->faults >= FAULT_STEPS) {
            outlet->faults = 0u;
            outlet->rest_from = now_ms();
            atomic_store(&outlet->resting, true);
        }
    }
    taskENTER_CRITICAL();
    apply(outlet);
    taskEXIT_CRITICAL();
}

void Front_DrivePower(bool on) { want(&s_drive, on); }
void Front_PlayerPower(bool on) { want(&s_player, on); }

bool Front_DrivePowered(void) {
    return atomic_load(&s_drive.wanted) && !atomic_load(&s_drive.resting);
}

void Front_PlayerFastCharge(bool on) {
    taskENTER_CRITICAL();
    s_fast_wanted = on;
    apply(&s_player);
    taskEXIT_CRITICAL();
}

/* --- Cradle ----------------------------------------------------------- */

bool Front_PlayerHere(void) {
    return atomic_load(&s_cradle.attached) && !atomic_load(&s_player.resting);
}

/* --- Button ----------------------------------------------------------- */

#define HOLD_STEPS 120u /* 1.2 s */

static atomic_int s_button;

static void check_button(void) {
    static uint8_t history = 0u;
    static uint32_t steps;
    static bool down = true, told = true; /* held while the dock starts: means nothing */
    history = (uint8_t)(history << 1 | (is_low(PIN_BUTTON_N) ? 1u : 0u));
    if (!down && (history & 7u) == 7u) {
        down = true, told = false, steps = 0u;
    } else if (down && (history & 7u) == 0u) {
        if (!told) {
            atomic_store(&s_button, BUTTON_PRESS);
        }
        down = false;
    } else if (down && !told && ++steps >= HOLD_STEPS) {
        told = true;
        atomic_store(&s_button, BUTTON_HOLD);
    }
}

DockButton Front_Button(void) {
    return (DockButton)atomic_exchange(&s_button, BUTTON_NONE);
}

/* --- Lights ----------------------------------------------------------- */

/* SK6812: a short high pulse is a 0, a longer one a 1. One bit is six of the SPI's,
 * 0.2 us each: 0.2 us high for a 0 and 0.6 us for a 1. */
#define LIGHT_BYTES 18u /* 24 bits x 6 / 8 */

static SPI_HandleTypeDef s_spi;
static DockView s_view;

static bool start_lights(void) {
    __HAL_RCC_SPI1_CLK_ENABLE();
    Pin_Setup(PIN_LED_DATA, GPIO_MODE_AF_PP, GPIO_PULLDOWN, GPIO_SPEED_FREQ_MEDIUM, GPIO_AF5_SPI1);
    s_spi.Instance = SPI1;
    s_spi.Init.Mode = SPI_MODE_MASTER;
    s_spi.Init.Direction = SPI_DIRECTION_2LINES_TXONLY;
    s_spi.Init.DataSize = SPI_DATASIZE_8BIT;
    s_spi.Init.CLKPolarity = SPI_POLARITY_LOW;
    s_spi.Init.CLKPhase = SPI_PHASE_1EDGE;
    s_spi.Init.NSS = SPI_NSS_SOFT;
    s_spi.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_32; /* 160 MHz / 32 = 5 MHz */
    s_spi.Init.FirstBit = SPI_FIRSTBIT_MSB;
    s_spi.Init.TIMode = SPI_TIMODE_DISABLE;
    s_spi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    s_spi.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    s_spi.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
    s_spi.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_ENABLE;
    return HAL_SPI_Init(&s_spi) == HAL_OK;
}

static void encode(uint8_t out[LIGHT_BYTES], Light light) {
    uint32_t colour = (uint32_t)light.green << 16 | (uint32_t)light.red << 8 | light.blue;
    for (unsigned i = 0; i < 24u; i += 4u) { /* four bits make three bytes */
        uint32_t bits = 0;
        for (unsigned k = 0; k < 4u; k++) {
            bits = bits << 6 | ((colour >> (23u - i - k)) & 1u ? 0x38u : 0x20u);
        }
        *out++ = (uint8_t)(bits >> 16);
        *out++ = (uint8_t)(bits >> 8);
        *out++ = (uint8_t)bits;
    }
}

static void draw_lights(void) {
    static uint8_t last[LIGHTS * LIGHT_BYTES], data[LIGHTS * LIGHT_BYTES];
    static uint8_t since;
    DockView view;
    Light lights[LIGHTS];
    taskENTER_CRITICAL();
    view = s_view;
    taskEXIT_CRITICAL();
    Lights_Draw(&view, now_ms(), lights);
    for (unsigned i = 0; i < LIGHTS; i++) {
        encode(&data[i * LIGHT_BYTES], lights[i]);
    }
    /* Now and then even if nothing changed: a spark may have upset them. */
    if (memcmp(data, last, sizeof(data)) != 0 || ++since == 0u) {
        memcpy(last, data, sizeof(data));
        vTaskSuspendAll(); /* a pause of 80 us would start again at the first light */
        (void)HAL_SPI_Transmit(&s_spi, data, sizeof(data), 10u);
        (void)xTaskResumeAll();
    }
}

void Front_Show(const DockView *view) {
    taskENTER_CRITICAL();
    s_view = *view;
    taskEXIT_CRITICAL();
}

/* --- Task ------------------------------------------------------------- */

static _Atomic uint32_t s_alive;

void Front_Alive(void) {
    atomic_store(&s_alive, now_ms());
}

static void front_task(void *parameters) {
    (void)parameters;
    TickType_t wake = xTaskGetTickCount();
    for (uint32_t step = 0;; step++) {
        (void)xTaskDelayUntil(&wake, STEP_MS);
        if (now_ms() - atomic_load(&s_alive) < STUCK_MS) {
            Board_FeedWatchdog();
        }
        check_button();
        Cradle_Sample(&s_cradle, read_millivolts(ADC_CHANNEL_6));
        watch(&s_drive);
        watch(&s_player);
        if (step % POWER_EVERY == 0u) {
            check_power();
        }
        if (step % LIGHTS_EVERY == 0u) {
            draw_lights();
        }
    }
}

bool Front_Start(void) {
    static StaticTask_t task;
    static StackType_t stack[512];

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    output(PIN_DRIVE_EN);
    output(PIN_PLAYER_EN);
    output(PIN_HUB_RESET_N);
    advertise_fast(false);
    Pin_Setup(PIN_DRIVE_FAULT_N, GPIO_MODE_INPUT, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    Pin_Setup(PIN_PLAYER_FAULT_N, GPIO_MODE_INPUT, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    Pin_Setup(PIN_PG_5V, GPIO_MODE_INPUT, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    Pin_Setup(PIN_BUTTON_N, GPIO_MODE_INPUT, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW, 0u);
    s_drive = (Outlet){ .port = GPIOC, .pin = GPIO_PIN_0, .fault_port = GPIOC, .fault_pin = GPIO_PIN_1 };
    s_player = (Outlet){ .port = GPIOC, .pin = GPIO_PIN_2, .fault_port = GPIOC, .fault_pin = GPIO_PIN_3 };
    (void)start_i2c(); /* tried again at every reading */
    if (!start_adc() || !start_lights()) {
        return false;
    }
    Front_Alive();
    Board_StartWatchdog();
    return xTaskCreateStatic(front_task, "front", 512u, NULL, 2u, stack, &task) != NULL;
}
