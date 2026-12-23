/* The device's audio ring (src/platform/dma.c), with a numbered signal in place
 * of the decoder and a hand-cranked I2S peripheral in place of SAI2. */
#include "nuno/audio_buffer.h"
#include "nuno/audio_i2s.h"
#include "nuno/audio_task.h"
#include "nuno/dma.h"

#include "unity.h"

#include <string.h>

/* --- Fake I2S --------------------------------------------------------- */

static AudioI2SRefill s_refill;
static const int32_t *s_ring;
static size_t s_words;
static bool s_streaming;
static int s_starts;

bool AudioI2S_Init(AudioI2SRefill refill) {
    s_refill = refill;
    return true;
}

bool AudioI2S_Start(const int32_t *ring, size_t words) {
    s_ring = ring;
    s_words = words;
    s_streaming = true;
    ++s_starts;
    return true;
}

void AudioI2S_Stop(void) {
    s_streaming = false;
}

bool AudioTask_Start(void) {
    return true;
}

/* --- Fake AudioBuffer: samples count 1, 2, 3... ------------------------ */

static int32_t s_block[AUDIO_BUFFER_SIZE];
static uint32_t s_next;
static int s_blocks_left;

/* All 32 bits take part, so a sample cut short or shifted would show. */
static int32_t sample(uint32_t number) {
    return (int32_t)(number * 0x9E3779B1u);
}

static void fill_block(void) {
    for (size_t i = 0; i < AUDIO_BUFFER_SIZE; ++i) {
        s_block[i] = sample(++s_next);
    }
}

int32_t *AudioBuffer_GetBuffer(void) {
    return s_block;
}

bool AudioBuffer_Done(void) {
    if (s_blocks_left == 0) {
        return false;
    }
    --s_blocks_left;
    fill_block();
    return true;
}

/* --- Helpers ---------------------------------------------------------- */

void setUp(void) {
    s_starts = 0;
    s_next = 0u;
    s_blocks_left = 1000;
    fill_block();
    TEST_ASSERT_TRUE(DMA_Init());
    DMA_StopTransfer();
}

void tearDown(void) {}

/* Send one half of the ring, as the hardware would, then let it refill. */
static void expect_half(int half, uint32_t first) {
    const int32_t *out = &s_ring[(size_t)half * s_words / 2u];
    for (size_t i = 0; i < s_words / 2u; ++i) {
        TEST_ASSERT_EQUAL_HEX32(sample(first + (uint32_t)i), out[i]);
    }
    s_refill(half);
}

/* --- Tests ------------------------------------------------------------ */

static void test_stream_is_continuous(void) {
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    TEST_ASSERT_TRUE(s_streaming);
    /* Long enough to cross many decoder blocks. */
    for (uint32_t i = 0; i < 200u; ++i) {
        expect_half((int)(i & 1u), 1u + i * (uint32_t)(s_words / 2u));
    }
}

static void test_start_twice_does_not_restart(void) {
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    TEST_ASSERT_EQUAL_INT(1, s_starts);
}

static void test_pause_keeps_position_and_stop_forgets_it(void) {
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    DMA_PauseTransfer();
    TEST_ASSERT_FALSE(s_streaming);
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    /* Only what already sat in the ring is skipped. */
    expect_half(0, 1u + (uint32_t)s_words);

    DMA_StopTransfer();
    s_next = 0u;
    fill_block();
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    expect_half(0, 1u);
}

static void test_end_of_stream_is_silent(void) {
    s_blocks_left = 0;
    TEST_ASSERT_TRUE(DMA_StartTransfer(NULL, 0u));
    size_t halves = AUDIO_BUFFER_SIZE / (s_words / 2u);
    for (size_t i = 0; i < halves; ++i) {
        expect_half((int)(i & 1u), 1u + (uint32_t)(i * s_words / 2u));
    }
    for (size_t i = 0; i < s_words; ++i) {
        TEST_ASSERT_EQUAL_INT32(0, s_ring[i]);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_stream_is_continuous);
    RUN_TEST(test_start_twice_does_not_restart);
    RUN_TEST(test_pause_keeps_position_and_stop_forgets_it);
    RUN_TEST(test_end_of_stream_is_silent);
    return UNITY_END();
}
