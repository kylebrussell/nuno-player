#include "nuno/screen.h"

#include "nuno/board_config.h"
#include "nuno/display_fb.h"
#include "nuno/platform.h"
#include "nuno/st7789.h"

#include "FreeRTOS.h"
#include "semphr.h"

/* One DMA block holds at most 65535 bytes, so a frame goes out in three. */
#define PIXELS_PER_CHUNK (ST7789_WIDTH * 80u)
#define FRAME_TIMEOUT_MS 100u /* takes 27 */
#define TEAR_TIMEOUT_MS  20u

/* 160 MHz / 80 / 1000 = 2 kHz, too fast to see. */
#define BACKLIGHT_PRESCALER 80u
#define BACKLIGHT_PERIOD    1000u

static SPI_HandleTypeDef s_spi;
static DMA_HandleTypeDef s_dma;
static SemaphoreHandle_t s_link; /* free while nobody uses the SPI link */
static SemaphoreHandle_t s_tear;
static StaticSemaphore_t s_link_storage;
static StaticSemaphore_t s_tear_storage;

/* What is still to be sent of a frame. */
static const uint16_t *s_next;
static size_t s_left;

/* --- SPI link --------------------------------------------------------- */

static void select_panel(bool selected) {
    HAL_GPIO_WritePin(BOARD_PIN_LCD_CS_N, selected ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static void set_data_mode(bool data) {
    HAL_GPIO_WritePin(BOARD_PIN_LCD_DC, data ? GPIO_PIN_SET : GPIO_PIN_RESET);
}

/* Commands are bytes, pixels are 16-bit words. The SPI is disabled between
 * transfers, which is when this may change. */
static void set_word_size(uint32_t size) {
    s_spi.Init.DataSize = size;
    MODIFY_REG(s_spi.Instance->CFG1, SPI_CFG1_DSIZE, size);
}

static void panel_reset(bool asserted) {
    HAL_GPIO_WritePin(BOARD_PIN_LCD_RST_N, asserted ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

static bool panel_command(uint8_t command, const uint8_t *params, size_t count) {
    set_word_size(SPI_DATASIZE_8BIT);
    select_panel(true);
    set_data_mode(false);
    bool ok = HAL_SPI_Transmit(&s_spi, &command, 1u, 10u) == HAL_OK;
    if (ok && count > 0u) {
        set_data_mode(true);
        ok = HAL_SPI_Transmit(&s_spi, params, (uint16_t)count, 10u) == HAL_OK;
    }
    select_panel(false);
    return ok;
}

/* Called for the first chunk by a task, and for the others by the interrupt. */
static bool send_chunk(void) {
    size_t chunk = (s_left > PIXELS_PER_CHUNK) ? PIXELS_PER_CHUNK : s_left;
    const uint16_t *pixels = s_next;
    s_next += chunk;
    s_left -= chunk;
    return HAL_SPI_Transmit_DMA(&s_spi, (const uint8_t *)pixels, (uint16_t)chunk) == HAL_OK;
}

/* Only starts it: chunk_done() gives the link back at the end. */
static bool panel_pixels(const uint16_t *pixels, size_t count) {
    set_word_size(SPI_DATASIZE_16BIT);
    set_data_mode(true);
    select_panel(true);
    s_next = pixels;
    s_left = count;
    return send_chunk();
}

/* Wait until the link is free, and keep it. */
static void take_link(void) {
    if (xSemaphoreTake(s_link, pdMS_TO_TICKS(FRAME_TIMEOUT_MS)) != pdTRUE) {
        (void)HAL_SPI_Abort(&s_spi);
        select_panel(false);
        (void)xSemaphoreTake(s_link, 0u); /* given after all, by an interrupt just before */
    }
}

static void give_link(void) {
    (void)xSemaphoreGive(s_link);
}

static void flush(const uint16_t *pixels) {
    take_link();
    /* Start just after the panel begins a refresh, so tearing stays put. */
    xSemaphoreTake(s_tear, 0u);
    (void)xSemaphoreTake(s_tear, pdMS_TO_TICKS(TEAR_TIMEOUT_MS));
    if (!ST7789_Flush(pixels)) {
        (void)HAL_SPI_Abort(&s_spi);
        select_panel(false);
        give_link();
    }
}

void Screen_Finish(void) {
    take_link();
    give_link();
}

static void give_from_isr(SemaphoreHandle_t semaphore) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(semaphore, &woken);
    portYIELD_FROM_ISR(woken);
}

static void chunk_done(bool ok) {
    if (!ok || s_left == 0u || !send_chunk()) {
        select_panel(false);
        give_from_isr(s_link);
    }
}

void HAL_SPI_TxCpltCallback(SPI_HandleTypeDef *spi) {
    (void)spi;
    chunk_done(true);
}

void HAL_SPI_ErrorCallback(SPI_HandleTypeDef *spi) {
    (void)spi;
    chunk_done(false);
}

void HAL_GPIO_EXTI_Rising_Callback(uint16_t pin) {
    (void)pin; /* the other inputs have their own handlers, see gpio.c */
    give_from_isr(s_tear);
}

void SPI1_IRQHandler(void) {
    HAL_SPI_IRQHandler(&s_spi);
}

void GPDMA1_Channel1_IRQHandler(void) {
    HAL_DMA_IRQHandler(&s_dma);
}

void EXTI10_IRQHandler(void) {
    HAL_GPIO_EXTI_IRQHandler(GPIO_PIN_10);
}

/* --- Bring-up --------------------------------------------------------- */

static void init_pins(void) {
    select_panel(false);
    panel_reset(true);
    Board_PinAlternate(BOARD_PIN_LCD_CS_N, 0u, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_LCD_DC, 0u, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_LCD_RST_N, 0u, GPIO_MODE_OUTPUT_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_LOW);
    Board_PinAlternate(BOARD_PIN_LCD_SCK, GPIO_AF5_SPI1, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_LCD_MOSI, GPIO_AF5_SPI1, GPIO_MODE_AF_PP, GPIO_NOPULL, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_LCD_TE, 0u, GPIO_MODE_IT_RISING, GPIO_PULLDOWN, GPIO_SPEED_FREQ_LOW);
    HAL_NVIC_SetPriority(EXTI10_IRQn, BOARD_IRQ_PRIORITY_LCD, 0u);
    HAL_NVIC_EnableIRQ(EXTI10_IRQn);
}

static bool init_spi(void) {
    __HAL_RCC_SPI1_CLK_ENABLE();
    s_spi.Instance = SPI1;
    s_spi.Init.Mode = SPI_MODE_MASTER;
    s_spi.Init.Direction = SPI_DIRECTION_2LINES_TXONLY;
    s_spi.Init.DataSize = SPI_DATASIZE_8BIT;
    s_spi.Init.CLKPolarity = SPI_POLARITY_LOW;
    s_spi.Init.CLKPhase = SPI_PHASE_1EDGE;
    s_spi.Init.NSS = SPI_NSS_SOFT;
    s_spi.Init.BaudRatePrescaler = SPI_BAUDRATEPRESCALER_4; /* 40 MHz; panel allows 62 */
    s_spi.Init.FirstBit = SPI_FIRSTBIT_MSB;
    s_spi.Init.TIMode = SPI_TIMODE_DISABLE;
    s_spi.Init.CRCCalculation = SPI_CRCCALCULATION_DISABLE;
    s_spi.Init.NSSPMode = SPI_NSS_PULSE_DISABLE;
    s_spi.Init.FifoThreshold = SPI_FIFO_THRESHOLD_01DATA;
    s_spi.Init.MasterKeepIOState = SPI_MASTER_KEEP_IO_STATE_ENABLE;
    if (HAL_SPI_Init(&s_spi) != HAL_OK) {
        return false;
    }

    __HAL_RCC_GPDMA1_CLK_ENABLE();
    s_dma.Instance = GPDMA1_Channel1;
    s_dma.Init.Request = GPDMA1_REQUEST_SPI1_TX;
    s_dma.Init.BlkHWRequest = DMA_BREQ_SINGLE_BURST;
    s_dma.Init.Direction = DMA_MEMORY_TO_PERIPH;
    s_dma.Init.SrcInc = DMA_SINC_INCREMENTED;
    s_dma.Init.DestInc = DMA_DINC_FIXED;
    s_dma.Init.SrcDataWidth = DMA_SRC_DATAWIDTH_HALFWORD;
    s_dma.Init.DestDataWidth = DMA_DEST_DATAWIDTH_HALFWORD;
    s_dma.Init.Priority = DMA_LOW_PRIORITY_LOW_WEIGHT;
    s_dma.Init.SrcBurstLength = 1u;
    s_dma.Init.DestBurstLength = 1u;
    s_dma.Init.TransferAllocatedPort = DMA_SRC_ALLOCATED_PORT1 | DMA_DEST_ALLOCATED_PORT0;
    s_dma.Init.TransferEventMode = DMA_TCEM_BLOCK_TRANSFER;
    s_dma.Init.Mode = DMA_NORMAL;
    if (HAL_DMA_Init(&s_dma) != HAL_OK) {
        return false;
    }
    __HAL_LINKDMA(&s_spi, hdmatx, s_dma);

    HAL_NVIC_SetPriority(GPDMA1_Channel1_IRQn, BOARD_IRQ_PRIORITY_LCD, 0u);
    HAL_NVIC_EnableIRQ(GPDMA1_Channel1_IRQn);
    HAL_NVIC_SetPriority(SPI1_IRQn, BOARD_IRQ_PRIORITY_LCD, 0u);
    HAL_NVIC_EnableIRQ(SPI1_IRQn);
    return true;
}

static void init_backlight(void) {
    __HAL_RCC_TIM2_CLK_ENABLE();
    TIM2->PSC = BACKLIGHT_PRESCALER - 1u;
    TIM2->ARR = BACKLIGHT_PERIOD - 1u;
    TIM2->CCR3 = 0u;
    TIM2->CCMR2 = TIM_CCMR2_OC3M_1 | TIM_CCMR2_OC3M_2 | TIM_CCMR2_OC3PE; /* PWM mode 1 */
    TIM2->CCER = TIM_CCER_CC3E;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
    Board_PinAlternate(BOARD_PIN_LCD_BL, GPIO_AF1_TIM2, GPIO_MODE_AF_PP, GPIO_PULLDOWN, GPIO_SPEED_FREQ_LOW);
}

bool Screen_Init(void) {
    static const ST7789_Bus bus = { panel_reset, panel_command, panel_pixels };

    s_link = xSemaphoreCreateBinaryStatic(&s_link_storage);
    s_tear = xSemaphoreCreateBinaryStatic(&s_tear_storage);
    init_backlight();
    init_pins();
    if (!init_spi() || !ST7789_Init(&bus)) {
        return false;
    }
    platform_gpio_write(PLATFORM_PIN_EN_4V, true);
    give_link();
    DisplayFb_SetFlush(flush);
    return true;
}

void Screen_SetBacklight(uint8_t percent) {
    if (percent > 100u) {
        percent = 100u;
    }
    TIM2->CCR3 = percent * BACKLIGHT_PERIOD / 100u;
}

void Screen_SetPower(bool on) {
    if (on) {
        platform_gpio_write(PLATFORM_PIN_EN_4V, true);
        take_link();
        (void)ST7789_Sleep(false);
        give_link();
    } else {
        Screen_SetBacklight(0u);
        take_link();
        (void)ST7789_Sleep(true);
        give_link();
        platform_gpio_write(PLATFORM_PIN_EN_4V, false);
    }
}
