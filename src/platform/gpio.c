#include "nuno/platform.h"

#include "nuno/board_config.h"

typedef struct {
    GPIO_TypeDef *port;
    uint16_t pin;
    bool output;
} PinMap;

/* Outputs start low: every rail off and the DAC held in reset. */
static const PinMap kPins[PLATFORM_PIN_COUNT] = {
    [PLATFORM_PIN_EN_1V8]        = { BOARD_PIN_EN_1V8,      true },
    [PLATFORM_PIN_EN_4V]         = { BOARD_PIN_EN_4V,       true },
    [PLATFORM_PIN_DAC_RESET_N]   = { BOARD_PIN_DAC_RESET_N, true },
    [PLATFORM_PIN_WHEEL_POWER]   = { BOARD_PIN_WHEEL_PWR_EN, true },
    [PLATFORM_PIN_WHEEL_CONFIG]  = { BOARD_PIN_WHEEL_CFG,   true },
    [PLATFORM_PIN_SD_POWER]      = { BOARD_PIN_SD_PWR_EN,   true },
    [PLATFORM_PIN_SD_DETECT_N]   = { BOARD_PIN_SD_DET_N,    false },
    [PLATFORM_PIN_USB_POWER_N]   = { BOARD_PIN_CHG_PG_N,    false },
    [PLATFORM_PIN_BATTERY_LOW_N] = { BOARD_PIN_GAUGE_ALRT_N, false },
    [PLATFORM_PIN_HOLD_N]        = { BOARD_PIN_HOLD_N,      false },
};

static void init_input(GPIO_TypeDef *port, uint32_t pin, uint32_t pull) {
    GPIO_InitTypeDef init = { .Pin = pin, .Mode = GPIO_MODE_INPUT, .Pull = pull };
    HAL_GPIO_Init(port, &init);
}

bool platform_gpio_init(void) {
    /* PB5 (wheel data) high would switch a 5.1k pull-down onto PA15 against
     * its JTAG pull-up, even in Stop 2. USB-C has its own resistors on PC2/3. */
    HAL_PWREx_DisableUCPDDeadBattery();

    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();
    __HAL_RCC_GPIOD_CLK_ENABLE();
    __HAL_RCC_GPIOE_CLK_ENABLE();
    __HAL_RCC_GPIOF_CLK_ENABLE();
    __HAL_RCC_GPIOG_CLK_ENABLE();

    for (size_t i = 0; i < PLATFORM_PIN_COUNT; ++i) {
        if (kPins[i].output) {
            HAL_GPIO_WritePin(kPins[i].port, kPins[i].pin, GPIO_PIN_RESET);
            GPIO_InitTypeDef init = {
                .Pin = kPins[i].pin,
                .Mode = GPIO_MODE_OUTPUT_PP,
                .Pull = GPIO_NOPULL,
                .Speed = GPIO_SPEED_FREQ_LOW,
            };
            HAL_GPIO_Init(kPins[i].port, &init);
        } else {
            init_input(kPins[i].port, kPins[i].pin, GPIO_PULLUP);
        }
    }

    /* Not used yet; stop them floating. The wheel lines must not feed a wheel
     * that is switched off, so those are pulled down. */
    init_input(BOARD_PIN_CHG_INT_N, GPIO_PULLUP);
    init_input(BOARD_PIN_WHEEL_CMD, GPIO_PULLDOWN);
    init_input(BOARD_PIN_WHEEL_BTN, GPIO_PULLDOWN);
    return true;
}

/* --- Change interrupts ------------------------------------------------ */

static void (*s_edge)(uint8_t input) = NULL;

void Board_InputChanged(uint8_t input) {
    if (s_edge) {
        s_edge(input);
    }
}

/* The board gives every input an interrupt line of its own. */
static void input_changed(uint8_t platform_pin) {
    __HAL_GPIO_EXTI_CLEAR_IT(kPins[platform_pin].pin);
    Board_InputChanged(platform_pin);
}

void EXTI1_IRQHandler(void)  { input_changed(PLATFORM_PIN_SD_DETECT_N); }
void EXTI6_IRQHandler(void)  { input_changed(PLATFORM_PIN_USB_POWER_N); }
void EXTI8_IRQHandler(void)  { input_changed(PLATFORM_PIN_BATTERY_LOW_N); }
void EXTI11_IRQHandler(void) { input_changed(PLATFORM_PIN_HOLD_N); }

void Board_WatchInputs(void (*edge)(uint8_t input)) {
    static const IRQn_Type lines[] = { EXTI1_IRQn, EXTI6_IRQn, EXTI8_IRQn, EXTI11_IRQn };
    s_edge = edge;
    for (size_t i = 0; i < PLATFORM_PIN_COUNT; ++i) {
        if (!kPins[i].output) {
            GPIO_InitTypeDef init = {
                .Pin = kPins[i].pin, .Mode = GPIO_MODE_IT_RISING_FALLING, .Pull = GPIO_PULLUP
            };
            HAL_GPIO_Init(kPins[i].port, &init);
        }
    }
    for (size_t i = 0; i < sizeof(lines) / sizeof(lines[0]); ++i) {
        HAL_NVIC_SetPriority(lines[i], BOARD_IRQ_PRIORITY_INPUT, 0u);
        HAL_NVIC_EnableIRQ(lines[i]);
    }
}

/* --- Pins ------------------------------------------------------------- */

void platform_gpio_write(uint8_t pin, bool state) {
    if (pin < PLATFORM_PIN_COUNT && kPins[pin].output) {
        HAL_GPIO_WritePin(kPins[pin].port, kPins[pin].pin,
                          state ? GPIO_PIN_SET : GPIO_PIN_RESET);
    }
}

bool platform_gpio_read(uint8_t pin) {
    return pin < PLATFORM_PIN_COUNT &&
           HAL_GPIO_ReadPin(kPins[pin].port, kPins[pin].pin) == GPIO_PIN_SET;
}

void Board_PinAlternate(GPIO_TypeDef *port, uint32_t pin, uint32_t function,
                        uint32_t mode, uint32_t pull, uint32_t speed) {
    GPIO_InitTypeDef init = {
        .Pin = pin, .Mode = mode, .Pull = pull, .Speed = speed, .Alternate = function
    };
    HAL_GPIO_Init(port, &init);
}
