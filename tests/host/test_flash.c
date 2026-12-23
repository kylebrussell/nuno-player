#include "nuno/board_config.h"
#include "nuno/library_cache.h"
#include "nuno/storage.h"
#include "unity.h"

#include <string.h>

/* Flash that only programs erased words, and can lose power at any step. */

uint8_t fake_flash[FAKE_FLASH_BYTES] __attribute__((aligned(128)));
FakeFlashRegisters fake_flash_registers;
char _sidata[1], _sdata[1], _edata[1]; /* the linker script's; an empty image */

static bool s_locked;
static int s_steps_left; /* until the power fails */
static uint8_t s_data[100000], s_loaded[sizeof(s_data)];

void setUp(void) {
    memset(fake_flash, 0xFF, sizeof(fake_flash));
    fake_flash_registers.OPTR = 0;
    s_locked = true;
    s_steps_left = 1 << 30;
    for (size_t i = 0; i < sizeof(s_data); ++i) s_data[i] = (uint8_t)(i * 31u + (i >> 8));
    memset(s_loaded, 0, sizeof(s_loaded));
}
void tearDown(void) {}

HAL_StatusTypeDef HAL_FLASH_Unlock(void) { s_locked = false; return HAL_OK; }
HAL_StatusTypeDef HAL_FLASH_Lock(void) { s_locked = true; return HAL_OK; }
HAL_StatusTypeDef HAL_ICACHE_Invalidate(void) { return HAL_OK; }

HAL_StatusTypeDef HAL_FLASHEx_Erase(FLASH_EraseInitTypeDef *pages, uint32_t *failed_page) {
    TEST_ASSERT_FALSE(s_locked);
    TEST_ASSERT_EQUAL(FLASH_BANK_2, pages->Banks);
    for (uint32_t i = 0; i < pages->NbPages; ++i) {
        if (s_steps_left-- <= 0) { *failed_page = i; return HAL_ERROR; }
        memset(fake_flash + FAKE_FLASH_BYTES / 2 + (pages->Page + i) * FLASH_PAGE_SIZE, 0xFF, FLASH_PAGE_SIZE);
    }
    return HAL_OK;
}

HAL_StatusTypeDef HAL_FLASH_Program(uint32_t type, uintptr_t address, uintptr_t data) {
    size_t size = type == FLASH_TYPEPROGRAM_BURST ? 128u : 16u;
    uint8_t *to = (uint8_t *)address;
    TEST_ASSERT_FALSE(s_locked);
    TEST_ASSERT_TRUE(to >= fake_flash + FAKE_FLASH_BYTES / 2 && to + size <= fake_flash + FAKE_FLASH_BYTES);
    TEST_ASSERT_EQUAL(0, (address - FLASH_BASE) % size);
    if (s_steps_left-- <= 0) return HAL_ERROR;
    for (size_t i = 0; i < size; ++i) TEST_ASSERT_EQUAL_HEX8(0xFF, to[i]);
    memcpy(to, (const void *)data, size);
    return HAL_OK;
}

static void test_round_trip(void) {
    static const size_t sizes[] = { 1, 16, 127, 128, 129, 8064, 8065, sizeof(s_data) };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        LibraryCache_Save(7u + i, s_data, sizes[i]);
        TEST_ASSERT_TRUE(s_locked);
        memset(s_loaded, 0, sizeof(s_loaded));
        TEST_ASSERT_TRUE(LibraryCache_Load(7u + i, s_loaded, sizes[i]));
        TEST_ASSERT_EQUAL_MEMORY(s_data, s_loaded, sizes[i]);
    }
}

static void test_refuses_what_does_not_match(void) {
    TEST_ASSERT_FALSE(LibraryCache_Load(1u, s_loaded, sizeof(s_loaded))); /* never saved */
    LibraryCache_Save(1u, s_data, 5000u);
    TEST_ASSERT_FALSE(LibraryCache_Load(2u, s_loaded, sizeof(s_loaded)));
    TEST_ASSERT_FALSE(LibraryCache_Load(1u, s_loaded, 4999u));
    fake_flash[FAKE_FLASH_BYTES / 2 + 128u + 3000u] ^= 4u;
    TEST_ASSERT_FALSE(LibraryCache_Load(1u, s_loaded, sizeof(s_loaded)));
    TEST_ASSERT_EACH_EQUAL_UINT8(0, s_loaded, sizeof(s_loaded));
}

static void test_leaves_the_firmware_alone(void) {
    fake_flash_registers.OPTR = FLASH_OPTR_SWAP_BANK;
    LibraryCache_Save(1u, s_data, 5000u);
    TEST_ASSERT_EACH_EQUAL_UINT8(0xFF, fake_flash, sizeof(fake_flash));
    fake_flash_registers.OPTR = 0;
    LibraryCache_Save(1u, s_data, FAKE_FLASH_BYTES / 2); /* does not fit */
    TEST_ASSERT_EACH_EQUAL_UINT8(0xFF, fake_flash, sizeof(fake_flash));
}

static void test_a_save_cut_short_is_never_loaded(void) {
    const size_t size = 20000u;
    for (int steps = 0;; ++steps) {
        s_steps_left = 1 << 30;
        LibraryCache_Save(1u, s_data, size);
        s_steps_left = steps;
        LibraryCache_Save(2u, s_data + 1, size);
        bool finished = s_steps_left >= 0;
        TEST_ASSERT_EQUAL(finished, LibraryCache_Load(2u, s_loaded, sizeof(s_loaded)));
        TEST_ASSERT_EQUAL(steps == 0, LibraryCache_Load(1u, s_loaded, sizeof(s_loaded)));
        if (finished) break;
        TEST_ASSERT_LESS_THAN(1000, steps);
    }
}

/* --- Settings and the like -------------------------------------------- */

static void test_places_are_separate(void) {
    uint8_t loaded[3000];
    TEST_ASSERT_FALSE(Storage_Load(STORAGE_SETTINGS, loaded, 20u)); /* never saved */
    for (int i = 0; i < 5; ++i) {
        TEST_ASSERT_TRUE(Storage_Save(STORAGE_SETTINGS, s_data + i, 20u));
        TEST_ASSERT_TRUE(Storage_Save(STORAGE_PLAYING, s_data + 100 + i, sizeof(loaded)));
        LibraryCache_Save(1u, s_data, sizeof(s_data));
        TEST_ASSERT_TRUE(Storage_Load(STORAGE_SETTINGS, loaded, 20u));
        TEST_ASSERT_EQUAL_MEMORY(s_data + i, loaded, 20u);
        TEST_ASSERT_TRUE(Storage_Load(STORAGE_PLAYING, loaded, sizeof(loaded)));
        TEST_ASSERT_EQUAL_MEMORY(s_data + 100 + i, loaded, sizeof(loaded));
        TEST_ASSERT_TRUE(LibraryCache_Load(1u, s_loaded, sizeof(s_loaded)));
    }
    TEST_ASSERT_FALSE(Storage_Load(STORAGE_SETTINGS, loaded, 21u)); /* another version's */
    TEST_ASSERT_FALSE(Storage_Save(STORAGE_SETTINGS, s_data, STORAGE_MAX_BYTES + 1u));
    TEST_ASSERT_TRUE(Storage_Save(STORAGE_SETTINGS, s_data, STORAGE_MAX_BYTES));
}

static void test_the_largest_catalog_leaves_the_settings_alone(void) {
    static uint8_t huge[FAKE_FLASH_BYTES / 2];
    uint8_t loaded[20];
    TEST_ASSERT_TRUE(Storage_Save(STORAGE_SETTINGS, s_data, sizeof(loaded)));
    size_t fits = 0;
    for (size_t size = sizeof(huge) - 6u * FLASH_PAGE_SIZE; size <= sizeof(huge); size += 1024u) {
        LibraryCache_Save(3u, huge, size);
        fits += LibraryCache_Load(3u, huge, sizeof(huge));
        TEST_ASSERT_TRUE(Storage_Load(STORAGE_SETTINGS, loaded, sizeof(loaded)));
        TEST_ASSERT_EQUAL_MEMORY(s_data, loaded, sizeof(loaded));
    }
    TEST_ASSERT_GREATER_THAN(0, fits);
}

static void test_losing_power_keeps_the_copy_before(void) {
    uint8_t loaded[600];
    TEST_ASSERT_TRUE(Storage_Save(STORAGE_SETTINGS, s_data, sizeof(loaded)));
    for (int steps = 0;; ++steps) {
        TEST_ASSERT_LESS_THAN(1000, steps);
        s_steps_left = steps;
        bool saved = Storage_Save(STORAGE_SETTINGS, s_data + 1 + steps, sizeof(loaded));
        s_steps_left = 1 << 30;
        TEST_ASSERT_TRUE(Storage_Load(STORAGE_SETTINGS, loaded, sizeof(loaded)));
        TEST_ASSERT_EQUAL_MEMORY(saved ? s_data + 1 + steps : s_data, loaded, sizeof(loaded));
        if (saved) break;
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_round_trip);
    RUN_TEST(test_refuses_what_does_not_match);
    RUN_TEST(test_leaves_the_firmware_alone);
    RUN_TEST(test_a_save_cut_short_is_never_loaded);
    RUN_TEST(test_places_are_separate);
    RUN_TEST(test_the_largest_catalog_leaves_the_settings_alone);
    RUN_TEST(test_losing_power_keeps_the_copy_before);
    return UNITY_END();
}
