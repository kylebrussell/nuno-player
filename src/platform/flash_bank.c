#include "flash_bank.h"

#include "nuno/board_config.h"

#include <string.h>

#define BANK_START  (FLASH_BASE + FLASH_BANK_BYTES)
#define BURST_BYTES (4u * FLASH_NB_WORDS_IN_BURST)

typedef struct {
    uint32_t magic;
    uint32_t key;
    uint32_t size;
    uint32_t checksum;
} Header; /* one quad-word, the smallest unit that can be written */

_Static_assert(sizeof(Header) == 16u, "header must be one quad-word");
_Static_assert(BURST_BYTES == FLASH_BANK_OVERHEAD, "the data starts on a burst");
_Static_assert(FLASH_PAGE_SIZE == FLASH_BANK_PAGE, "page size of the STM32U5");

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
    return image_end <= BANK_START && !(FLASH->OPTR & FLASH_OPTR_SWAP_BANK);
}

const void *FlashBank_Find(uint32_t page, uint32_t magic, size_t capacity, uint32_t *key, size_t *size) {
    uintptr_t start = BANK_START + page * FLASH_BANK_PAGE;
    const void *data = (const void *)(start + BURST_BYTES);
    Header header;
    memcpy(&header, (const void *)start, sizeof(header));
    if (!bank_is_free() || header.magic != magic || header.size > capacity ||
        header.size > FLASH_BANK_BYTES - page * FLASH_BANK_PAGE - BURST_BYTES ||
        checksum(data, header.size) != header.checksum) {
        return NULL;
    }
    *key = header.key;
    *size = header.size;
    return data;
}

static bool erase(uint32_t page, size_t bytes) {
    FLASH_EraseInitTypeDef pages = {0};
    uint32_t failed_page = 0u;
    pages.TypeErase = FLASH_TYPEERASE_PAGES;
    pages.Banks = FLASH_BANK_2;
    pages.Page = page; /* the header's page goes first */
    pages.NbPages = (bytes + FLASH_BANK_PAGE - 1u) / FLASH_BANK_PAGE;
    return HAL_FLASHEx_Erase(&pages, &failed_page) == HAL_OK;
}

static bool write_data(uintptr_t start, const uint8_t *data, size_t size) {
    static uint32_t burst[FLASH_NB_WORDS_IN_BURST];
    for (size_t done = 0u; done < size; done += BURST_BYTES) {
        size_t left = size - done;
        memset(burst, 0xFF, sizeof(burst));
        memcpy(burst, data + done, (left < BURST_BYTES) ? left : BURST_BYTES);
        if (HAL_FLASH_Program(FLASH_TYPEPROGRAM_BURST, start + done, (uintptr_t)burst) != HAL_OK) {
            return false;
        }
    }
    return true;
}

bool FlashBank_Save(uint32_t page, uint32_t magic, uint32_t key, const void *data, size_t size) {
    if (!bank_is_free() || size > FLASH_BANK_BYTES - page * FLASH_BANK_PAGE - BURST_BYTES ||
        HAL_FLASH_Unlock() != HAL_OK) {
        return false;
    }
    uintptr_t start = BANK_START + page * FLASH_BANK_PAGE;
    Header header = { magic, key, size, checksum(data, size) };
    bool ok = erase(page, BURST_BYTES + size) && write_data(start + BURST_BYTES, data, size) &&
              HAL_FLASH_Program(FLASH_TYPEPROGRAM_QUADWORD, start, (uintptr_t)&header) == HAL_OK;
    (void)HAL_FLASH_Lock();
    /* The instruction cache also holds data read from flash. */
    (void)HAL_ICACHE_Invalidate();
    return ok;
}
