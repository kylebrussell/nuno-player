#ifndef NUNO_BOARD_CONFIG_H
#define NUNO_BOARD_CONFIG_H

/* Stands in for the real header in test_library_cache.c: the few parts of the ST
 * library that library_cache_flash.c uses, on an array instead of flash. */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FAKE_FLASH_BYTES (4u * 1024u * 1024u)
extern uint8_t fake_flash[FAKE_FLASH_BYTES];

#define FLASH_BASE                  ((uintptr_t)fake_flash)
#define FLASH_PAGE_SIZE             0x2000u
#define FLASH_NB_WORDS_IN_BURST     32u
#define FLASH_BANK_2                2u
#define FLASH_TYPEERASE_PAGES       1u
#define FLASH_TYPEPROGRAM_BURST     2u
#define FLASH_TYPEPROGRAM_QUADWORD  3u
#define FLASH_OPTR_SWAP_BANK        1u

typedef enum { HAL_OK, HAL_ERROR } HAL_StatusTypeDef;
typedef struct { uint32_t OPTR; } FakeFlashRegisters;
extern FakeFlashRegisters fake_flash_registers;
#define FLASH (&fake_flash_registers)

typedef struct {
    uint32_t TypeErase, Banks, Page, NbPages;
} FLASH_EraseInitTypeDef;

HAL_StatusTypeDef HAL_FLASH_Unlock(void);
HAL_StatusTypeDef HAL_FLASH_Lock(void);
HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *pages, uint32_t *failed_page);
HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uintptr_t address, uintptr_t data);
HAL_StatusTypeDef HAL_ICACHE_Invalidate(void);

#endif /* NUNO_BOARD_CONFIG_H */
