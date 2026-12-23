#include "nuno/platform.h"

#include "nuno/board_config.h"

/*
 * The Click Wheel's data line on SPI3, with the wheel as the master: about 55 kHz,
 * clock idling high, data read on the rising edge. SPI3 is the one SPI that keeps
 * receiving in Stop 2, so the press that wakes the player is not lost.
 *
 * It handles 16 bits at a time at most, so a word arrives as two halves.
 */

#define QUEUE_WORDS 8u /* 0.1 s of a finger going round */

static volatile uint32_t s_queue[QUEUE_WORDS];
static volatile uint32_t s_written;
static volatile uint32_t s_read;
static volatile bool s_lost;

static void enable(void) {
    SPI3->IFCR = SPI_IFCR_OVRC;
    SPI3->IER = SPI_IER_RXPIE | SPI_IER_OVRIE;
    SPI3->CR1 = SPI_CR1_SPE;
}

/* Also empties the receive buffer. */
static void disable(void) {
    SPI3->CR1 = 0u;
    SPI3->IER = 0u;
}

bool platform_wheel_start(void) {
    __HAL_RCC_SPI3_CLK_ENABLE();
    __HAL_RCC_SPI3_FORCE_RESET();
    __HAL_RCC_SPI3_RELEASE_RESET();
    __HAL_RCC_SPI3_CLKAM_ENABLE(); /* keeps running in Stop 2 */

    Board_PinAlternate(BOARD_PIN_WHEEL_CLK, GPIO_AF6_SPI3, GPIO_MODE_AF_PP,
                       GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
    Board_PinAlternate(BOARD_PIN_WHEEL_DATA, GPIO_AF6_SPI3, GPIO_MODE_AF_PP,
                       GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);

    /* 16-bit frames, reported in pairs. The CRC length stays at its reset value. */
    SPI3->CFG1 = (7u << SPI_CFG1_CRCSIZE_Pos) | (15u << SPI_CFG1_DSIZE_Pos) |
                 (1u << SPI_CFG1_FTHLV_Pos);
    /* Slave, receive only, always selected. */
    SPI3->CFG2 = SPI_CFG2_CPOL | SPI_CFG2_CPHA | SPI_CFG2_LSBFRST | SPI_CFG2_SSM | SPI_CFG2_COMM_1;
    SPI3->CR2 = 0u; /* no end to the transfer */

    s_read = s_written;
    s_lost = false;
    enable();
    HAL_NVIC_SetPriority(SPI3_IRQn, BOARD_IRQ_PRIORITY_INPUT, 0u);
    HAL_NVIC_EnableIRQ(SPI3_IRQn);
    return true;
}

void platform_wheel_stop(void) {
    if (__HAL_RCC_SPI3_IS_CLK_DISABLED()) {
        return;
    }
    HAL_NVIC_DisableIRQ(SPI3_IRQn);
    disable();
    HAL_NVIC_ClearPendingIRQ(SPI3_IRQn);
    __HAL_RCC_SPI3_CLK_DISABLE();
}

void platform_wheel_realign(void) {
    HAL_NVIC_DisableIRQ(SPI3_IRQn);
    disable();
    enable();
    HAL_NVIC_EnableIRQ(SPI3_IRQn);
}

WheelLinkResult platform_wheel_read(uint32_t *word) {
    if (s_lost) {
        /* A queued press may have lost its release. Discard the stale backlog
         * and acknowledge the loss together, before accepting more words. */
        HAL_NVIC_DisableIRQ(SPI3_IRQn);
        s_read = s_written;
        s_lost = false;
        HAL_NVIC_EnableIRQ(SPI3_IRQn);
        return WHEEL_LINK_LOST;
    }
    if (s_read == s_written) {
        /* A release missing its last clock never raises RXP. */
        return (SPI3->SR & SPI_SR_RXPLVL) ? WHEEL_LINK_PARTIAL : WHEEL_LINK_EMPTY;
    }
    *word = s_queue[s_read % QUEUE_WORDS];
    s_read++;
    return WHEEL_LINK_WORD;
}

void SPI3_IRQHandler(void) {
    while (SPI3->SR & SPI_SR_RXP) {
        uint32_t word = SPI3->RXDR; /* two frames, the first in the lower half */
        if (s_written - s_read < QUEUE_WORDS) {
            s_queue[s_written % QUEUE_WORDS] = word;
            s_written++;
        } else {
            s_lost = true;
        }
    }
    if (SPI3->SR & SPI_SR_OVR) {
        s_lost = true;
        SPI3->IFCR = SPI_IFCR_OVRC;
    }
    Board_InputChanged(BOARD_INPUT_WHEEL);
}
