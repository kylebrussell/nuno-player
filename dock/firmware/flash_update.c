#include "flash_update.h"

#include "front.h"
#include "update.h"

#include "nuno/board_config.h"

#include "FreeRTOS.h"
#include "task.h"

/* The flash has two halves. The processor starts in the one that an option byte puts
 * at 0x08000000; the other then is at 0x08200000. A half is always erased by its own
 * number, wherever it is at the moment. */

/* Survives a restart, but not a power cut. */
#define TRIAL_REGISTER (TAMP->BKP1R)
#define TRIAL_MARK     0x54524900u
#define TRIAL_STARTS   3u

static bool swapped(void) {
    return (FLASH->OPTR & FLASH_OPTR_SWAP_BANK) != 0u;
}

static void swap_and_restart(void) {
    FLASH_OBProgramInitTypeDef options = {
        .OptionType = OPTIONBYTE_USER,
        .USERType = OB_USER_SWAP_BANK,
        .USERConfig = swapped() ? OB_SWAP_BANK_DISABLE : OB_SWAP_BANK_ENABLE,
    };
    if (HAL_FLASH_Unlock() == HAL_OK && HAL_FLASH_OB_Unlock() == HAL_OK && HAL_FLASHEx_OBProgram(&options) == HAL_OK) {
        (void)HAL_FLASH_OB_Launch(); /* restarts */
    }
    (void)HAL_FLASH_OB_Lock();
    (void)HAL_FLASH_Lock();
}

static void unlock_register(void) {
    __HAL_RCC_PWR_CLK_ENABLE();
    HAL_PWR_EnableBkUpAccess();
    __HAL_RCC_RTCAPB_CLK_ENABLE();
}

void FlashUpdate_CheckTrial(void) {
    unlock_register();
    uint32_t mark = TRIAL_REGISTER;
    if ((mark & ~0xFFu) != TRIAL_MARK) {
        return;
    }
    if ((mark & 0xFFu) >= TRIAL_STARTS) {
        TRIAL_REGISTER = 0u;
        swap_and_restart();
        return;
    }
    TRIAL_REGISTER = mark + 1u;
}

void FlashUpdate_Approve(void) {
    TRIAL_REGISTER = 0u;
}

static bool erase(void *context, uint32_t size) {
    (void)context;
    FLASH_EraseInitTypeDef pages = {
        .TypeErase = FLASH_TYPEERASE_PAGES,
        .Banks = swapped() ? FLASH_BANK_1 : FLASH_BANK_2,
        .Page = 0u,
        .NbPages = (size + FLASH_PAGE_SIZE - 1u) / FLASH_PAGE_SIZE,
    };
    uint32_t failed = 0u;
    return HAL_FLASHEx_Erase(&pages, &failed) == HAL_OK;
}

static bool write(void *context, uint32_t offset, const void *block) {
    (void)context;
    Front_Alive();
    return HAL_FLASH_Program(FLASH_TYPEPROGRAM_BURST, FLASH_BASE + FLASH_BANK_SIZE + offset, (uint32_t)(uintptr_t)block) == HAL_OK;
}

_Static_assert(UPDATE_BLOCK == FLASH_NB_WORDS_IN_BURST * 4u, "one burst");

void FlashUpdate_Look(const DockFiles *files) {
    const UpdateFlash flash = {
        .running = (const uint8_t *)FLASH_BASE,
        .spare = (const uint8_t *)(FLASH_BASE + FLASH_BANK_SIZE),
        .capacity = FLASH_BANK_SIZE,
        .erase = erase,
        .write = write,
    };
    if (HAL_FLASH_Unlock() != HAL_OK) {
        return;
    }
    (void)HAL_ICACHE_Disable(); /* or it would show the spare half as it was before */
    UpdateResult result = Update_Install(files, &flash);
    (void)HAL_ICACHE_Enable();
    (void)HAL_FLASH_Lock();
    if (result == UPDATE_INSTALLED) {
        TRIAL_REGISTER = TRIAL_MARK;
        taskENTER_CRITICAL();
        swap_and_restart();
        taskEXIT_CRITICAL();
        TRIAL_REGISTER = 0u; /* it did not restart, so nothing has changed */
    }
}
