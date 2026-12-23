#ifndef NUNO_BOARD_CONFIG_H
#define NUNO_BOARD_CONFIG_H

#include "stm32u5xx_hal.h"
#include <stdbool.h>

/*
 * nuno-mini board rev D: STM32U5A5ZJT6Q.
 *
 * Each pin expands to "port, pin", so it can be passed straight to functions
 * such as HAL_GPIO_ReadPin(BOARD_PIN_LCD_TE). Names match the schematic nets
 * (hardware/gen/design.py).
 */

/* Audio. Port G pins 2..8 run at 1.8 V from VDDIO2, like the DAC. */
#define BOARD_PIN_I2S_SCLK     GPIOG, GPIO_PIN_2   /* SAI2_SCK_B, from the DAC */
#define BOARD_PIN_I2S_LRCK     GPIOG, GPIO_PIN_3   /* SAI2_FS_B, from the DAC */
#define BOARD_PIN_I2S_SDATA    GPIOG, GPIO_PIN_5   /* SAI2_SD_B */
#define BOARD_PIN_DAC_INT_N    GPIOG, GPIO_PIN_6
#define BOARD_PIN_I2C3_SCL     GPIOG, GPIO_PIN_7
#define BOARD_PIN_I2C3_SDA     GPIOG, GPIO_PIN_8
#define BOARD_PIN_DAC_RESET_N  GPIOD, GPIO_PIN_15

/* microSD on SDMMC1 */
#define BOARD_PIN_SD_D0        GPIOC, GPIO_PIN_8
#define BOARD_PIN_SD_D1        GPIOC, GPIO_PIN_9
#define BOARD_PIN_SD_D2        GPIOC, GPIO_PIN_10
#define BOARD_PIN_SD_D3        GPIOC, GPIO_PIN_11
#define BOARD_PIN_SD_CLK_MCU   GPIOC, GPIO_PIN_12
#define BOARD_PIN_SD_CMD       GPIOD, GPIO_PIN_2
#define BOARD_PIN_SD_PWR_EN    GPIOD, GPIO_PIN_0
#define BOARD_PIN_SD_DET_N     GPIOD, GPIO_PIN_1

/* Display on SPI1, backlight on TIM2 channel 3 */
#define BOARD_PIN_LCD_TE       GPIOE, GPIO_PIN_10
#define BOARD_PIN_LCD_RST_N    GPIOE, GPIO_PIN_11
#define BOARD_PIN_LCD_CS_N     GPIOE, GPIO_PIN_12
#define BOARD_PIN_LCD_SCK      GPIOE, GPIO_PIN_13
#define BOARD_PIN_LCD_DC       GPIOE, GPIO_PIN_14
#define BOARD_PIN_LCD_MOSI     GPIOE, GPIO_PIN_15
#define BOARD_PIN_LCD_BL       GPIOB, GPIO_PIN_10

/* Charger and fuel gauge share I2C1 */
#define BOARD_PIN_I2C1_SCL     GPIOB, GPIO_PIN_8
#define BOARD_PIN_I2C1_SDA     GPIOB, GPIO_PIN_9
#define BOARD_PIN_CHG_INT_N    GPIOE, GPIO_PIN_2
#define BOARD_PIN_CHG_PG_N     GPIOE, GPIO_PIN_6
#define BOARD_PIN_GAUGE_ALRT_N GPIOF, GPIO_PIN_8

/* USB 2.0 high speed */
#define BOARD_PIN_USB_DM       GPIOA, GPIO_PIN_11
#define BOARD_PIN_USB_DP       GPIOA, GPIO_PIN_12

/* Rails and USB-C current advertisement (ADC1 inputs 3 and 4) */
#define BOARD_PIN_EN_1V8       GPIOE, GPIO_PIN_4
#define BOARD_PIN_EN_4V        GPIOE, GPIO_PIN_5
#define BOARD_PIN_USB_CC1      GPIOC, GPIO_PIN_2
#define BOARD_PIN_USB_CC2      GPIOC, GPIO_PIN_3

/* Click Wheel port. Clock and data are SPI3 with the wheel as master. */
#define BOARD_PIN_WHEEL_CLK    GPIOB, GPIO_PIN_3
#define BOARD_PIN_WHEEL_CMD    GPIOB, GPIO_PIN_4   /* data to the wheel, unused */
#define BOARD_PIN_WHEEL_DATA   GPIOB, GPIO_PIN_5
#define BOARD_PIN_WHEEL_CFG    GPIOB, GPIO_PIN_6
#define BOARD_PIN_WHEEL_PWR_EN GPIOB, GPIO_PIN_7
#define BOARD_PIN_WHEEL_BTN    GPIOE, GPIO_PIN_0   /* spare input */
#define BOARD_PIN_HOLD_N       GPIOF, GPIO_PIN_11

/*
 * Interrupt priorities (0 = most urgent). Handlers that call FreeRTOS must sit
 * at 5 or below, see configMAX_SYSCALL_INTERRUPT_PRIORITY.
 */
#define BOARD_IRQ_PRIORITY_AUDIO 5u
#define BOARD_IRQ_PRIORITY_SD    6u
#define BOARD_IRQ_PRIORITY_USB   6u
#define BOARD_IRQ_PRIORITY_LCD   7u
#define BOARD_IRQ_PRIORITY_INPUT 8u

/* Configure one pin for a peripheral. */
void Board_PinAlternate(GPIO_TypeDef *port, uint32_t pin, uint32_t function,
                        uint32_t mode, uint32_t pull, uint32_t speed);

/* 160 MHz from the 16 MHz crystal, plus the peripheral clocks. */
void Board_ClockInit(void);
/* The part of it that has to be repeated after Stop 2. */
void Board_StartClocks(void);

/* I2C1 is available with the audio rail and the DAC bus still off. */
bool Board_InitPowerBus(void);

/* Call `edge` from an interrupt whenever one of the platform inputs changes or
 * the wheel has sent something, which also wakes the processor from Stop 2. */
#define BOARD_INPUT_WHEEL PLATFORM_PIN_COUNT
void Board_WatchInputs(void (*edge)(uint8_t input));
void Board_InputChanged(uint8_t input);

/* Restart a player that has stopped responding: once started, the watchdog has to
 * be fed at least every two minutes, also while asleep. */
void Board_StartWatchdog(void);
void Board_FeedWatchdog(void);

/* Unrecoverable error: stop in the debugger if there is one, else restart. */
void Board_Fault(void) __attribute__((noreturn));

#endif /* NUNO_BOARD_CONFIG_H */
