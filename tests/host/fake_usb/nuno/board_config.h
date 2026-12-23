#ifndef NUNO_BOARD_CONFIG_H
#define NUNO_BOARD_CONFIG_H

/* Test doubles for USB and SD. Power and clock controls do nothing here. */
#include <stdbool.h>
#include <stdint.h>

typedef enum { HAL_OK, HAL_ERROR } HAL_StatusTypeDef;
typedef struct { uint32_t PeriphClockSelection, UsbPhyClockSelection; } RCC_PeriphCLKInitTypeDef;
typedef struct { uint32_t VOSR; } FakePower;

#define PWR                                             (&(FakePower){ 1u })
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
#define Board_PinAlternate(pin, af, mode, pull, speed)  ((void)(mode), (void)(pull))
#define GPIO_MODE_AF_PP                                 1u
#define GPIO_MODE_ANALOG                                2u
#define GPIO_PULLUP                                     1u
#define GPIO_NOPULL                                     0u
#define HAL_NVIC_SetPriority(irq, priority, sub)        ((void)0)
#define HAL_NVIC_EnableIRQ(irq)                         ((void)0)
#define HAL_NVIC_DisableIRQ(irq)                        ((void)0)
uint32_t HAL_GetTick(void);
#define HAL_GetUIDw0()                                  0x12345678u
#define HAL_GetUIDw1()                                  0x9ABCDEF0u
#define HAL_GetUIDw2()                                  0x0BADF00Du

typedef struct {
    uint32_t Instance, ErrorCode;
    struct { uint32_t ClockEdge, ClockPowerSave, BusWide, HardwareFlowControl, ClockDiv; } Init;
} SD_HandleTypeDef;
typedef struct { uint32_t LogBlockNbr; } HAL_SD_CardInfoTypeDef;
#define SDMMC1                                          1u
#define SDMMC_CLOCK_EDGE_RISING                          1u
#define SDMMC_CLOCK_POWER_SAVE_ENABLE                    1u
#define SDMMC_BUS_WIDE_4B                                1u
#define SDMMC_HARDWARE_FLOW_CONTROL_ENABLE               1u
#define __HAL_RCC_SDMMC1_CLK_ENABLE()                    ((void)0)
#define __HAL_RCC_SDMMC1_FORCE_RESET()                   ((void)0)
#define __HAL_RCC_SDMMC1_RELEASE_RESET()                 ((void)0)
#define HAL_SD_CARD_TRANSFER                             4u
#define HAL_SD_CARD_PROGRAMMING                          7u
#define HAL_SD_ERROR_NONE                                0u
#define HAL_SD_Init(sd)                                  HAL_OK
#define HAL_SD_Abort(sd)                                 HAL_OK
#define HAL_SD_IRQHandler(sd)                            ((void)0)
HAL_StatusTypeDef HAL_SD_GetCardInfo(SD_HandleTypeDef *sd, HAL_SD_CardInfoTypeDef *info);
HAL_StatusTypeDef HAL_SD_ReadBlocks_DMA(SD_HandleTypeDef *sd, uint8_t *data, uint32_t sector, uint32_t count);
HAL_StatusTypeDef HAL_SD_WriteBlocks_DMA(SD_HandleTypeDef *sd, const uint8_t *data, uint32_t sector, uint32_t count);
uint32_t HAL_SD_GetCardState(SD_HandleTypeDef *sd);
uint32_t HAL_SD_GetError(const SD_HandleTypeDef *sd);
void HAL_SD_RxCpltCallback(SD_HandleTypeDef *sd);
void HAL_SD_TxCpltCallback(SD_HandleTypeDef *sd);

#endif
