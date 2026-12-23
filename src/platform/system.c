#include "nuno/board_config.h"

/* Clocks, the HAL time base and fault handling. */

void Board_StartClocks(void) {
    if (HAL_PWREx_ControlVoltageScaling(PWR_REGULATOR_VOLTAGE_SCALE1) != HAL_OK) {
        Board_Fault();
    }

    /* 16 MHz crystal x 10 = 160 MHz. HSI16 feeds I2C and the ADC, HSI48 the SD
     * card, so none of them depend on the PLL. */
    RCC_OscInitTypeDef osc = {0};
    osc.OscillatorType = RCC_OSCILLATORTYPE_HSE | RCC_OSCILLATORTYPE_HSI |
                         RCC_OSCILLATORTYPE_HSI48;
    osc.HSEState = RCC_HSE_ON;
    osc.HSIState = RCC_HSI_ON;
    osc.HSICalibrationValue = RCC_HSICALIBRATION_DEFAULT;
    osc.HSI48State = RCC_HSI48_ON;
    osc.PLL.PLLState = RCC_PLL_ON;
    osc.PLL.PLLSource = RCC_PLLSOURCE_HSE;
    osc.PLL.PLLMBOOST = RCC_PLLMBOOST_DIV1;
    osc.PLL.PLLM = 1;
    osc.PLL.PLLN = 10;
    osc.PLL.PLLP = 2;
    osc.PLL.PLLQ = 2;
    osc.PLL.PLLR = 1;
    osc.PLL.PLLRGE = RCC_PLLVCIRANGE_1;
    osc.PLL.PLLFRACN = 0;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        Board_Fault();
    }

    RCC_ClkInitTypeDef clk = {0};
    clk.ClockType = RCC_CLOCKTYPE_SYSCLK | RCC_CLOCKTYPE_HCLK | RCC_CLOCKTYPE_PCLK1 |
                    RCC_CLOCKTYPE_PCLK2 | RCC_CLOCKTYPE_PCLK3;
    clk.SYSCLKSource = RCC_SYSCLKSOURCE_PLLCLK;
    clk.AHBCLKDivider = RCC_SYSCLK_DIV1;
    clk.APB1CLKDivider = RCC_HCLK_DIV1;
    clk.APB2CLKDivider = RCC_HCLK_DIV1;
    clk.APB3CLKDivider = RCC_HCLK_DIV1;
    if (HAL_RCC_ClockConfig(&clk, FLASH_LATENCY_4) != HAL_OK) {
        Board_Fault();
    }
}

void Board_ClockInit(void) {
    __HAL_RCC_PWR_CLK_ENABLE();

    /* The board fits the inductor for the internal switching regulator. */
    if (HAL_PWREx_ConfigSupply(PWR_SMPS_SUPPLY) != HAL_OK) {
        Board_Fault();
    }
    Board_StartClocks();

    /* SAI2 is clocked by the DAC; its kernel clock only has to exist. */
    RCC_PeriphCLKInitTypeDef periph = {0};
    periph.PeriphClockSelection = RCC_PERIPHCLK_I2C1 | RCC_PERIPHCLK_I2C3 |
                                  RCC_PERIPHCLK_SPI1 | RCC_PERIPHCLK_SPI3 | RCC_PERIPHCLK_ADCDAC |
                                  RCC_PERIPHCLK_SAI2 | RCC_PERIPHCLK_ICLK |
                                  RCC_PERIPHCLK_SDMMC;
    periph.I2c1ClockSelection = RCC_I2C1CLKSOURCE_HSI;
    periph.I2c3ClockSelection = RCC_I2C3CLKSOURCE_HSI;
    periph.Spi1ClockSelection = RCC_SPI1CLKSOURCE_PCLK2;
    periph.Spi3ClockSelection = RCC_SPI3CLKSOURCE_HSI; /* can start itself in Stop 2 */
    periph.AdcDacClockSelection = RCC_ADCDACCLKSOURCE_HSI;
    periph.Sai2ClockSelection = RCC_SAI2CLKSOURCE_HSI;
    periph.IclkClockSelection = RCC_CLK48CLKSOURCE_HSI48;
    periph.SdmmcClockSelection = RCC_SDMMCCLKSOURCE_CLK48;
    if (HAL_RCCEx_PeriphCLKConfig(&periph) != HAL_OK || HAL_ICACHE_Enable() != HAL_OK) {
        Board_Fault();
    }
}

/* --- HAL time base ---------------------------------------------------- */

/* FreeRTOS owns SysTick, so the HAL counts milliseconds on TIM7. Called by
 * HAL_Init() and again whenever the core clock changes. */
HAL_StatusTypeDef HAL_InitTick(uint32_t priority) {
    __HAL_RCC_TIM7_CLK_ENABLE();
    TIM7->CR1 = TIM_CR1_URS;                         /* forced updates raise no interrupt */
    TIM7->PSC = HAL_RCC_GetPCLK1Freq() / 1000000u - 1u; /* APB1 is undivided */
    TIM7->ARR = 1000u - 1u;
    TIM7->EGR = TIM_EGR_UG;
    TIM7->DIER = TIM_DIER_UIE;
    TIM7->CR1 |= TIM_CR1_CEN;
    HAL_NVIC_SetPriority(TIM7_IRQn, priority, 0u);
    HAL_NVIC_EnableIRQ(TIM7_IRQn);
    uwTickPrio = priority;
    return HAL_OK;
}

/* The HAL times its waits with this, also while the clocks restart after Stop 2
 * with interrupts masked. The timer is then read directly. */
uint32_t HAL_GetTick(void) {
    if (__get_PRIMASK() && (TIM7->SR & TIM_SR_UIF)) {
        TIM7->SR = ~TIM_SR_UIF;
        HAL_IncTick();
    }
    return uwTick;
}

void HAL_SuspendTick(void) {
    TIM7->DIER = 0u;
}

void HAL_ResumeTick(void) {
    TIM7->DIER = TIM_DIER_UIE;
}

void TIM7_IRQHandler(void) {
    if (TIM7->SR & TIM_SR_UIF) { /* unless HAL_GetTick() has already counted it */
        TIM7->SR = ~TIM_SR_UIF;
        HAL_IncTick();
    }
}

/* --- Watchdog --------------------------------------------------------- */

void Board_StartWatchdog(void) {
    __HAL_DBGMCU_FREEZE_IWDG(); /* while a debugger has stopped the processor */
    IWDG->KR = 0xCCCCu;         /* start */
    IWDG->KR = 0x5555u;         /* unlock */
    IWDG->PR = 8u;              /* 32 kHz / 1024 */
    IWDG->RLR = 4095u;          /* 131 s */
    Board_FeedWatchdog();
}

void Board_FeedWatchdog(void) {
    IWDG->KR = 0xAAAAu;
}

/* --- Faults ----------------------------------------------------------- */

void Board_Fault(void) {
    __disable_irq();
    if (CoreDebug->DHCSR & CoreDebug_DHCSR_C_DEBUGEN_Msk) {
        __BKPT(0);
    }
    NVIC_SystemReset();
}

/* Reading a flash word that was being written when the power went raises this.
 * Only the music index is ever written, and it has a checksum of its own. */
void NMI_Handler(void) {
    if (__HAL_FLASH_GET_FLAG(FLASH_FLAG_ECCD)) {
        __HAL_FLASH_CLEAR_FLAG(FLASH_FLAG_ECCD);
        return;
    }
    Board_Fault();
}
void HardFault_Handler(void)  { Board_Fault(); }
void MemManage_Handler(void)  { Board_Fault(); }
void BusFault_Handler(void)   { Board_Fault(); }
void UsageFault_Handler(void) { Board_Fault(); }
