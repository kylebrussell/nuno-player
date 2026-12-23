#ifndef NUNO_BOARD_CONFIG_H
#define NUNO_BOARD_CONFIG_H

/* Stands in for the real header in test_usb_drive.c. The port's power and clocks
 * do nothing here. */
#include <stdbool.h>
#include <stdint.h>

typedef enum { HAL_OK, HAL_ERROR } HAL_StatusTypeDef;
typedef struct { uint32_t PeriphClockSelection, UsbPhyClockSelection; } RCC_PeriphCLKInitTypeDef;
typedef struct { uint32_t VOSR; } FakePower;
static FakePower fake_power = { 1u };

#define PWR                                             (&fake_power)
#define PWR_VOSR_USBBOOSTRDY                            1u
#define RCC_PERIPHCLK_USBPHY                            1u
#define RCC_USBPHYCLKSOURCE_HSE                         1u
#define HAL_RCCEx_PeriphCLKConfig(clock)                ((void)(clock), HAL_OK)
#define HAL_PWREx_EnableVddUSB()                        ((void)0)
#define HAL_PWREx_DisableVddUSB()                       ((void)0)
#define HAL_PWREx_EnableUSBHSTranceiverSupply()         HAL_OK
#define HAL_PWREx_DisableUSBHSTranceiverSupply()        ((void)0)
#define HAL_SYSCFG_SetOTGPHYReferenceClockSelection(s)  ((void)0)
#define HAL_SYSCFG_EnableOTGPHY(state)                  ((void)0)
#define __HAL_RCC_SYSCFG_CLK_ENABLE()                   ((void)0)
#define __HAL_RCC_GPIOA_CLK_ENABLE()                    ((void)0)
#define __HAL_RCC_USB_OTG_HS_CLK_ENABLE()               ((void)0)
#define __HAL_RCC_USB_OTG_HS_CLK_DISABLE()              ((void)0)
#define __HAL_RCC_USBPHYC_CLK_ENABLE()                  ((void)0)
#define __HAL_RCC_USBPHYC_CLK_DISABLE()                 ((void)0)
#define Board_PinAlternate(...)                         ((void)0)
#define HAL_NVIC_SetPriority(irq, priority, sub)        ((void)0)
#define HAL_GetTick()                                   0u
#define HAL_GetUIDw0()                                  0x12345678u
#define HAL_GetUIDw1()                                  0x9ABCDEF0u
#define HAL_GetUIDw2()                                  0x0BADF00Du

#endif
