#include "nuno/library_cache.h"

#include "flash_bank.h"
#include "nuno/music_catalog.h"

#include <string.h>

/* The catalog, at the start of the second flash bank. */

#define CACHE_PAGE  0u
#define CACHE_MAGIC 0x4F4E554Eu /* "NUNO" */

_Static_assert(FLASH_BANK_OVERHEAD + NUNO_CATALOG_BYTES + 1024u <= FLASH_BANK_CACHE_BYTES,
               "catalog must fit in front of the settings");

bool LibraryCache_Load(uint32_t key, void *data, size_t capacity) {
    uint32_t saved_key = 0u;
    size_t size = 0u;
    const void *saved = FlashBank_Find(CACHE_PAGE, CACHE_MAGIC, capacity, &saved_key, &size);
    if (!saved || saved_key != key) {
        return false;
    }
    memcpy(data, saved, size);
    return true;
}

void LibraryCache_Save(uint32_t key, const void *data, size_t size) {
    if (size <= FLASH_BANK_CACHE_BYTES - FLASH_BANK_OVERHEAD) {
        (void)FlashBank_Save(CACHE_PAGE, CACHE_MAGIC, key, data, size);
    }
}
