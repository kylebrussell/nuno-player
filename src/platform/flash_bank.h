#ifndef NUNO_FLASH_BANK_H
#define NUNO_FLASH_BANK_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * The processor's second flash bank, which the firmware leaves free. It runs from
 * the first, which carries on while the second is erased or written.
 *
 * A block of data goes after a header that is written last, so a save cut short
 * by a power failure leaves nothing that looks valid.
 */

#define FLASH_BANK_BYTES     (2u * 1024u * 1024u) /* of the 4 MB STM32U5A5ZJ */
#define FLASH_BANK_PAGE      8192u
#define FLASH_BANK_OVERHEAD  128u /* taken by the header */

/* At the end of the bank, for storage_flash.c. */
#define FLASH_BANK_STORAGE_PAGES 4u
#define FLASH_BANK_CACHE_BYTES   (FLASH_BANK_BYTES - FLASH_BANK_STORAGE_PAGES * FLASH_BANK_PAGE)

/* The data saved at a page, or NULL if there is none that is complete and no
 * larger than `capacity`. */
const void *FlashBank_Find(uint32_t page, uint32_t magic, size_t capacity, uint32_t *key, size_t *size);
bool FlashBank_Save(uint32_t page, uint32_t magic, uint32_t key, const void *data, size_t size);

#endif /* NUNO_FLASH_BANK_H */
