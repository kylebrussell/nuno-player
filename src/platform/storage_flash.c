#include "nuno/storage.h"

#include "flash_bank.h"

#include <string.h>

/*
 * Two pages for each place, at the end of the second flash bank. A save goes to
 * the one that does not hold the latest copy, and the higher number wins. This
 * part of the flash is good for 100,000 saves.
 */

#define STORAGE_MAGIC 0x5641534Eu /* "NSAV" */

_Static_assert(2u * STORAGE_COUNT == FLASH_BANK_STORAGE_PAGES, "two pages for each place");
_Static_assert(FLASH_BANK_OVERHEAD + STORAGE_MAX_BYTES <= FLASH_BANK_PAGE, "one page is enough");

static uint32_t first_page(StoragePlace place) {
    return FLASH_BANK_CACHE_BYTES / FLASH_BANK_PAGE + 2u * (uint32_t)place;
}

/* The latest copy, with its number and which of the two pages it is on. */
static const void *find_latest(StoragePlace place, uint32_t *number, size_t *size, uint32_t *which) {
    const void *latest = NULL;
    for (uint32_t i = 0u; i < 2u; ++i) {
        uint32_t found_number = 0u;
        size_t found_size = 0u;
        const void *found = FlashBank_Find(first_page(place) + i, STORAGE_MAGIC + (uint32_t)place,
                                           STORAGE_MAX_BYTES, &found_number, &found_size);
        if (found && (!latest || (int32_t)(found_number - *number) > 0)) {
            latest = found;
            *number = found_number;
            *size = found_size;
            *which = i;
        }
    }
    return latest;
}

bool Storage_Load(StoragePlace place, void *data, size_t size) {
    uint32_t number = 0u, which = 0u;
    size_t saved_size = 0u;
    const void *saved = find_latest(place, &number, &saved_size, &which);
    if (!saved || saved_size != size) {
        return false;
    }
    memcpy(data, saved, size);
    return true;
}

bool Storage_Save(StoragePlace place, const void *data, size_t size) {
    uint32_t number = 0u, which = 1u;
    size_t saved_size = 0u;
    if (size > STORAGE_MAX_BYTES) {
        return false;
    }
    (void)find_latest(place, &number, &saved_size, &which);
    return FlashBank_Save(first_page(place) + (which ^ 1u), STORAGE_MAGIC + (uint32_t)place,
                          number + 1u, data, size);
}
