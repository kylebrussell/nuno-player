#include "nuno/library_cache.h"

#include "nuno/board_config.h"
#include "nuno/music_catalog.h"

#include <string.h>

/*
 * The catalog, kept in the processor's second flash bank. The firmware runs from
 * the first, which carries on while the second is erased or written.
 *
 * Saving erases the header first and writes it last, so a save cut short by a
 * power failure leaves nothing that looks valid.
 */

#define BANK_BYTES   (2u * 1024u * 1024u) /* of the 4 MB STM32U5A5ZJ */
#define CACHE_START  (FLASH_BASE + BANK_BYTES)
#define CACHE_MAGIC  0x4F4E554Eu /* "NUNO" */
#define BURST_BYTES  (4u * FLASH_NB_WORDS_IN_BURST)
#define DATA_START   (CACHE_START + BURST_BYTES)

typedef struct {
    uint32_t magic;
    uint32_t key;
    uint32_t size;
    uint32_t checksum;
} CacheHeader; /* one quad-word, the smallest unit that can be written */

_Static_assert(sizeof(CacheHeader) == 16u, "header must be one quad-word");
_Static_assert(BURST_BYTES + NUNO_CATALOG_BYTES + 1024u <= BANK_BYTES, "catalog must fit the bank");

/* CRC-32, four bits at a time. */
static uint32_t checksum(const void *data, size_t size) {
    static const uint32_t table[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u,
        0x4DB26158u, 0x5005713Cu, 0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu,
    };
    const uint8_t *bytes = data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0u; i < size; ++i) {
        crc ^= bytes[i];
        crc = (crc >> 4) ^ table[crc & 15u];
        crc = (crc >> 4) ^ table[crc & 15u];
    }
    return ~crc;
}

/* False if the firmware has grown into the second bank, or the option bytes have
 * swapped the two. */
static bool bank_is_free(void) {
    extern char _sidata[], _sdata[], _edata[]; /* from the linker script */
    uintptr_t image_end = (uintptr_t)_sidata + (uintptr_t)(_edata - _sdata);
    return image_end <= CACHE_START && !(FLASH->OPTR & FLASH_OPTR_SWAP_BANK);
}

bool LibraryCache_Load(uint32_t key, void *data, size_t capacity) {
    CacheHeader header;
    memcpy(&header, (const void *)CACHE_START, sizeof(header));
    if (!bank_is_free() || header.magic != CACHE_MAGIC || header.key != key ||
        header.size > capacity || header.size > BANK_BYTES - BURST_BYTES ||
        checksum((const void *)DATA_START, header.size) != header.checksum) {
        return false;
    }
    memcpy(data, (const void *)DATA_START, header.size);
    return true;
}

static bool erase(size_t bytes) {
    FLASH_EraseInitTypeDef pages = {0};
    uint32_t failed_page = 0u;
    pages.TypeErase = FLASH_TYPEERASE_PAGES;
    pages.Banks = FLASH_BANK_2;
    pages.Page = 0u; /* the header's page goes first */
    pages.NbPages = (bytes + FLASH_PAGE_SIZE - 1u) / FLASH_PAGE_SIZE;
    return HAL_FLASHEx_Erase(&pages, &failed_page) == HAL_OK;
}

static bool write_data(const uint8_t *data, size_t size) {
    static uint32_t burst[FLASH_NB_WORDS_IN_BURST];
    for (size_t done = 0u; done < size; done += BURST_BYTES) {
        size_t left = size - done;
        memset(burst, 0xFF, sizeof(burst));
        memcpy(burst, data + done, (left < BURST_BYTES) ? left : BURST_BYTES);
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_BURST, DATA_START + done, (uintptr_t)burst) != HAL_OK) {
            return false;
        }
    }
    return true;
}

void LibraryCache_Save(uint32_t key, const void *data, size_t size) {
    if (!bank_is_free() || size > BANK_BYTES - BURST_BYTES || HAL_FLASH_Unlock() != HAL_OK) {
        return;
    }
    CacheHeader header = { CACHE_MAGIC, key, size, checksum(data, size) };
    if (erase(BURST_BYTES + size) && write_data(data, size)) {
        (void)HAL_FLASH_Program(FLASH_TYPEPROGRAM_QUADWORD, CACHE_START, (uintptr_t)&header);
    }
    (void)HAL_FLASH_Lock();
    /* The instruction cache also holds data read from flash. */
    (void)HAL_ICACHE_Invalidate();
}
