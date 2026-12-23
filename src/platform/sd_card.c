#include "nuno/sd_card.h"

#include "nuno/board_config.h"
#include "nuno/platform.h"
#include "nuno/sleep.h"

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "ff.h"
#include "diskio.h"

#include <string.h>

#define SECTOR_SIZE       512u
#define BOUNCE_SECTORS    8u
#define TIMEOUT_MS        1000u /* cards may take 500 ms over a write */
#define ATTEMPTS          3
#define POWER_UP_MS       20u
#define POWER_DOWN_MS     20u

static SD_HandleTypeDef s_sd;
static FATFS s_volume;
static bool s_ready = false;   /* card initialised */
static bool s_mounted = false;
static bool s_raw = false;     /* open for sector access instead */
static SemaphoreHandle_t s_done = NULL;
static StaticSemaphore_t s_done_storage;
static uint32_t s_bounce[BOUNCE_SECTORS * SECTOR_SIZE / sizeof(uint32_t)];

/* --- Card ------------------------------------------------------------- */

static void connect_pins(bool connected) {
    /* With the card's supply off, driven or pulled-up pins would feed it. */
    uint32_t mode = connected ? GPIO_MODE_AF_PP : GPIO_MODE_ANALOG;
    uint32_t pull = connected ? GPIO_PULLUP : GPIO_NOPULL;
    Board_PinAlternate(BOARD_PIN_SD_D0, GPIO_AF12_SDMMC1, mode, pull, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_SD_D1, GPIO_AF12_SDMMC1, mode, pull, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_SD_D2, GPIO_AF12_SDMMC1, mode, pull, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_SD_D3, GPIO_AF12_SDMMC1, mode, pull, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_SD_CMD, GPIO_AF12_SDMMC1, mode, pull, GPIO_SPEED_FREQ_HIGH);
    Board_PinAlternate(BOARD_PIN_SD_CLK_MCU, GPIO_AF12_SDMMC1, mode, GPIO_NOPULL, GPIO_SPEED_FREQ_HIGH);
}

static void card_off(void) {
    s_ready = false;
    HAL_NVIC_DisableIRQ(SDMMC1_IRQn);
    connect_pins(false);
    platform_gpio_write(PLATFORM_PIN_SD_POWER, false);
}

static bool card_on(void) {
    if (!s_done) {
        s_done = xSemaphoreCreateBinaryStatic(&s_done_storage);
    }
    /* Start from no power, so a card left in a strange state resets. */
    card_off();
    platform_delay_ms(POWER_DOWN_MS);
    platform_gpio_write(PLATFORM_PIN_SD_POWER, true);
    platform_delay_ms(POWER_UP_MS);
    connect_pins(true);

    __HAL_RCC_SDMMC1_CLK_ENABLE();
    __HAL_RCC_SDMMC1_FORCE_RESET();
    __HAL_RCC_SDMMC1_RELEASE_RESET();

    memset(&s_sd, 0, sizeof(s_sd));
    s_sd.Instance = SDMMC1;
    s_sd.Init.ClockEdge = SDMMC_CLOCK_EDGE_RISING;
    s_sd.Init.ClockPowerSave = SDMMC_CLOCK_POWER_SAVE_ENABLE;
    s_sd.Init.BusWide = SDMMC_BUS_WIDE_4B;
    s_sd.Init.HardwareFlowControl = SDMMC_HARDWARE_FLOW_CONTROL_ENABLE;
    s_sd.Init.ClockDiv = 1u; /* 48 MHz / 2 = 24 MHz, the default-speed limit is 25 */
    if (HAL_SD_Init(&s_sd) != HAL_OK) {
        card_off();
        return false;
    }

    HAL_NVIC_SetPriority(SDMMC1_IRQn, BOARD_IRQ_PRIORITY_SD, 0u);
    HAL_NVIC_EnableIRQ(SDMMC1_IRQn);
    s_ready = true;
    return true;
}

static bool wait_until_idle(void) {
    uint32_t start = HAL_GetTick();
    while (SdCard_Present()) {
        if (HAL_SD_GetCardState(&s_sd) == HAL_SD_CARD_TRANSFER) {
            return true;
        }
        if (HAL_GetTick() - start >= TIMEOUT_MS) {
            return false;
        }
        vTaskDelay(1u);
    }
    return false;
}

static bool write_complete(void) {
    /* The DMA interrupt can precede the end of card programming. A status
     * command can also report an error even when the card is idle again. */
    return wait_until_idle() && HAL_SD_GetError(&s_sd) == HAL_SD_ERROR_NONE;
}

static bool try_transfer(bool write, void *buffer, uint32_t sector, uint32_t count) {
    for (int attempt = 0; attempt < ATTEMPTS; ++attempt) {
        xSemaphoreTake(s_done, 0u);
        if (wait_until_idle() &&
            (write ? HAL_SD_WriteBlocks_DMA(&s_sd, buffer, sector, count)
                   : HAL_SD_ReadBlocks_DMA(&s_sd, buffer, sector, count)) == HAL_OK &&
            xSemaphoreTake(s_done, pdMS_TO_TICKS(TIMEOUT_MS)) == pdTRUE &&
            HAL_SD_GetError(&s_sd) == HAL_SD_ERROR_NONE) {
            return !write || write_complete();
        }
        (void)HAL_SD_Abort(&s_sd);
        if (!SdCard_Present()) {
            return false;
        }
    }
    return false;
}

static bool transfer(bool write, void *buffer, uint32_t sector, uint32_t count) {
    Sleep_Hold(); /* the card interface stops with the clocks */
    bool ok = try_transfer(write, buffer, sector, count);
    Sleep_Release();
    return ok;
}

static void transfer_finished(void) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_done, &woken);
    portYIELD_FROM_ISR(woken);
}

void HAL_SD_RxCpltCallback(SD_HandleTypeDef *sd) {
    (void)sd;
    transfer_finished();
}

void HAL_SD_TxCpltCallback(SD_HandleTypeDef *sd) {
    (void)sd;
    transfer_finished();
}

void HAL_SD_ErrorCallback(SD_HandleTypeDef *sd) {
    (void)sd;
    transfer_finished();
}

void SDMMC1_IRQHandler(void) {
    HAL_SD_IRQHandler(&s_sd);
}

/* --- FatFs disk interface --------------------------------------------- */

DSTATUS disk_status(BYTE drive) {
    if (drive != 0u || !SdCard_Present()) {
        return STA_NOINIT | STA_NODISK;
    }
    return s_ready ? STA_PROTECT : (STA_NOINIT | STA_PROTECT);
}

DSTATUS disk_initialize(BYTE drive) {
    if (drive == 0u && !s_ready && SdCard_Present()) {
        (void)card_on();
    }
    return disk_status(drive);
}

DRESULT disk_read(BYTE drive, BYTE *buffer, LBA_t sector, UINT count) {
    if (drive != 0u || !s_ready) {
        return RES_NOTRDY;
    }
    if (((uintptr_t)buffer & 3u) == 0u) {
        return transfer(false, buffer, sector, count) ? RES_OK : RES_ERROR;
    }
    /* The card's DMA only writes to word-aligned memory. */
    while (count > 0u) {
        UINT chunk = (count > BOUNCE_SECTORS) ? BOUNCE_SECTORS : count;
        if (!transfer(false, s_bounce, sector, chunk)) {
            return RES_ERROR;
        }
        memcpy(buffer, s_bounce, chunk * SECTOR_SIZE);
        buffer += chunk * SECTOR_SIZE;
        sector += chunk;
        count -= chunk;
    }
    return RES_OK;
}

DRESULT disk_ioctl(BYTE drive, BYTE command, void *buffer) {
    (void)drive;
    (void)buffer;
    return (command == CTRL_SYNC) ? RES_OK : RES_PARERR;
}

/* FatFs guards each volume, and itself, with one of these. */
static SemaphoreHandle_t s_fat_mutex[FF_VOLUMES + 1];
static StaticSemaphore_t s_fat_mutex_storage[FF_VOLUMES + 1];

int ff_mutex_create(int volume) {
    if (!s_fat_mutex[volume]) {
        s_fat_mutex[volume] = xSemaphoreCreateMutexStatic(&s_fat_mutex_storage[volume]);
    }
    return s_fat_mutex[volume] != NULL;
}

void ff_mutex_delete(int volume) {
    (void)volume; /* kept for the next mount */
}

int ff_mutex_take(int volume) {
    return xSemaphoreTake(s_fat_mutex[volume], pdMS_TO_TICKS(FF_FS_TIMEOUT)) == pdTRUE;
}

void ff_mutex_give(int volume) {
    xSemaphoreGive(s_fat_mutex[volume]);
}

/* --- Volume ----------------------------------------------------------- */

bool SdCard_Present(void) {
    return !platform_gpio_read(PLATFORM_PIN_SD_DETECT_N);
}

bool SdCard_IsMounted(void) {
    return s_mounted;
}

bool SdCard_Mount(void) {
    if (!s_mounted && !s_raw && SdCard_Present()) {
        s_mounted = f_mount(&s_volume, "", 1u) == FR_OK;
        if (!s_mounted) {
            SdCard_Unmount();
        }
    }
    return s_mounted;
}

void SdCard_Unmount(void) {
    (void)f_mount(NULL, "", 0u);
    s_mounted = false;
    if (s_raw) {
        (void)wait_until_idle(); /* best effort if unplugged after a failed write */
        s_raw = false;
    }
    card_off();
}

/* --- Sectors ---------------------------------------------------------- */

bool SdCard_OpenRaw(void) {
    if (!s_raw) {
        SdCard_Unmount();
        s_raw = SdCard_Present() && card_on();
    }
    return s_raw;
}

uint32_t SdCard_SectorCount(void) {
    HAL_SD_CardInfoTypeDef info;
    if (!s_raw || !SdCard_Present() || HAL_SD_GetCardInfo(&s_sd, &info) != HAL_OK) {
        return 0u;
    }
    return info.LogBlockNbr;
}

bool SdCard_ReadRaw(void *buffer, uint32_t sector, uint32_t count) {
    return s_raw && transfer(false, buffer, sector, count);
}

bool SdCard_WriteRaw(const void *buffer, uint32_t sector, uint32_t count) {
    return s_raw && transfer(true, (void *)buffer, sector, count);
}

bool SdCard_SyncRaw(void) {
    if (!s_raw) {
        return false;
    }
    Sleep_Hold();
    /* The HAL keeps its last error until the next transfer. That one has been
     * reported already, and would otherwise refuse every eject from here on. */
    s_sd.ErrorCode = HAL_SD_ERROR_NONE;
    bool ok = write_complete();
    Sleep_Release();
    return ok;
}
