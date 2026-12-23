#ifndef DOCK_PINS_H
#define DOCK_PINS_H

#include "stm32u5xx_hal.h"

/* Nuno Disc Ripper main board rev A, STM32U5A5RJT6Q. Names match the schematic nets
 * (dock/hardware/gen/design.py). Each is "port, pin". */

#define PIN_VIN_SENSE      GPIOA, GPIO_PIN_0   /* ADC1 input 5: the charger's voltage x 0.1446 */
#define PIN_CC_SENSE       GPIOA, GPIO_PIN_1   /* ADC1 input 6: the player's 5.1k, if it is there */
#define PIN_DBG_TX         GPIOA, GPIO_PIN_2   /* USART2, 115200 baud */
#define PIN_LED_DATA       GPIOA, GPIO_PIN_7   /* SPI1 */
#define PIN_USB_DM         GPIOA, GPIO_PIN_11
#define PIN_USB_DP         GPIOA, GPIO_PIN_12
#define PIN_SCL            GPIOB, GPIO_PIN_6   /* I2C1: the USB-C power chip */
#define PIN_SDA            GPIOB, GPIO_PIN_7
#define PIN_DRIVE_EN       GPIOC, GPIO_PIN_0
#define PIN_DRIVE_FAULT_N  GPIOC, GPIO_PIN_1
#define PIN_PLAYER_EN      GPIOC, GPIO_PIN_2
#define PIN_PLAYER_FAULT_N GPIOC, GPIO_PIN_3
#define PIN_HUB_RESET_N    GPIOC, GPIO_PIN_6
#define PIN_CC_1A5         GPIOC, GPIO_PIN_7   /* high offers the player 1.5 A, floating 0.5 A */
#define PIN_PG_5V          GPIOC, GPIO_PIN_8
#define PIN_BUTTON_N       GPIOC, GPIO_PIN_9

/* Interrupts. Those that call FreeRTOS must be 5 or higher. */
#define IRQ_PRIORITY_USB   6u

void Pin_Setup(GPIO_TypeDef *port, uint32_t pin, uint32_t mode, uint32_t pull, uint32_t speed, uint32_t function);

#endif /* DOCK_PINS_H */
