#include "nuno/sleep.h"

#include "nuno/board_config.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdatomic.h>

/*
 * LPTIM1 measures the sleep and ends it. It counts milliseconds from the internal
 * 32 kHz oscillator, which is good to a few percent. The board's 32.768 kHz
 * crystal would be more accurate, but pressing the centre button disturbs it: ST
 * errata ES0553, 2.2.1 (the button is on PC13).
 */
#define TIMER_PRESCALE_32 (LPTIM_CFGR_PRESC_2 | LPTIM_CFGR_PRESC_0)
#define TIMER_MAX_MS      65535u
#define TIMER_WAIT_LOOPS  200000u /* register writes cross clock domains: about 0.1 ms */

static atomic_int s_holds = 1; /* the App task's */
static bool s_ready = false;

bool Sleep_Init(void) {
    RCC_OscInitTypeDef osc = {0};
    osc.OscillatorType = RCC_OSCILLATORTYPE_LSI;
    osc.LSIState = RCC_LSI_ON;
    osc.LSIDiv = RCC_LSI_DIV1;
    osc.PLL.PLLState = RCC_PLL_NONE;
    if (HAL_RCC_OscConfig(&osc) != HAL_OK) {
        return false;
    }
    __HAL_RCC_LPTIM1_CONFIG(RCC_LPTIM1CLKSOURCE_LSI);
    __HAL_RCC_LPTIM1_CLK_ENABLE();
    __HAL_RCC_LPTIM1_CLKAM_ENABLE(); /* keeps running in Stop 2 */
    __HAL_RCC_WAKEUPSTOP_CLK_CONFIG(RCC_STOP_WAKEUPCLOCK_HSI);
    HAL_NVIC_SetPriority(LPTIM1_IRQn, BOARD_IRQ_PRIORITY_INPUT, 0u);
    HAL_NVIC_EnableIRQ(LPTIM1_IRQn);
    s_ready = true;
    return true;
}

void Sleep_Hold(void) {
    atomic_fetch_add(&s_holds, 1);
}

void Sleep_Release(void) {
    atomic_fetch_sub(&s_holds, 1);
}

/* Errata 2.12.1: never clear the enable bit, reset the timer instead. */
static void timer_reset(void) {
    __HAL_RCC_LPTIM1_FORCE_RESET();
    __HAL_RCC_LPTIM1_RELEASE_RESET();
    HAL_NVIC_ClearPendingIRQ(LPTIM1_IRQn);
}

static bool timer_wait(uint32_t flag) {
    for (uint32_t i = 0u; i < TIMER_WAIT_LOOPS; ++i) {
        if (LPTIM1->ISR & flag) {
            LPTIM1->ICR = flag;
            return true;
        }
    }
    return false;
}

static bool timer_start(uint32_t ms) {
    timer_reset();
    LPTIM1->CFGR = TIMER_PRESCALE_32;
    LPTIM1->CR = LPTIM_CR_ENABLE;
    LPTIM1->DIER = LPTIM_DIER_ARRMIE;
    if (!timer_wait(LPTIM_ISR_DIEROK)) {
        return false;
    }
    LPTIM1->ARR = ms - 1u;
    if (!timer_wait(LPTIM_ISR_ARROK)) {
        return false;
    }
    LPTIM1->CR |= LPTIM_CR_SNGSTRT;
    return true;
}

static uint32_t timer_elapsed(uint32_t ms) {
    if (LPTIM1->ISR & LPTIM_ISR_ARRM) {
        return ms;
    }
    /* The counter runs on another clock; two equal readings are a valid one. */
    uint32_t count = LPTIM1->CNT, again;
    while ((again = LPTIM1->CNT) != count) {
        count = again;
    }
    return count;
}

void LPTIM1_IRQHandler(void) {
    timer_reset(); /* normally done before interrupts are back on */
}

static void enter_stop_2(void) {
    /* Errata 2.2.13: with flash prefetch on, an interrupt in the last few cycles
     * before sleeping hangs the chip. ST's sheet for the smaller U575 adds HSI48
     * and the cache to the list, so they go off as well. */
    __HAL_FLASH_PREFETCH_BUFFER_DISABLE();
    __HAL_RCC_HSI48_DISABLE();
    (void)HAL_ICACHE_Disable();
    __DSB();
    __ISB();
    HAL_PWREx_EnterSTOP2Mode(PWR_STOPENTRY_WFI);
    (void)HAL_ICACHE_Enable();
    Board_StartClocks();
    __HAL_FLASH_PREFETCH_BUFFER_ENABLE();
}

void Sleep_SuppressTicks(uint32_t ticks) {
    if (!s_ready || atomic_load(&s_holds) > 0) {
        return; /* the idle hook sleeps lightly until the next tick */
    }
    uint32_t ms = (ticks < TIMER_MAX_MS) ? ticks : TIMER_MAX_MS;

    /* With interrupts masked they still end the sleep, but are handled only once
     * the clocks and the time are right again. */
    __disable_irq();
    if (eTaskConfirmSleepModeStatus() == eAbortSleep || atomic_load(&s_holds) > 0 || !timer_start(ms)) {
        timer_reset();
        __enable_irq();
        return;
    }
    const uint32_t start = uwTick;
    SysTick->CTRL &= ~SysTick_CTRL_ENABLE_Msk;
    SCB->ICSR = SCB_ICSR_PENDSTCLR_Msk;
    HAL_SuspendTick();
    HAL_NVIC_ClearPendingIRQ(TIM7_IRQn);

    enter_stop_2();

    uint32_t elapsed = timer_elapsed(ms);
    timer_reset();
    HAL_NVIC_ClearPendingIRQ(TIM7_IRQn);
    uwTick = start + elapsed;
    vTaskStepTick(elapsed);
    SysTick->VAL = 0u;
    SysTick->CTRL |= SysTick_CTRL_ENABLE_Msk;
    __enable_irq();
}
