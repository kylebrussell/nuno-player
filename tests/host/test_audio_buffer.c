/* The block ring (src/core/audio/audio_buffer.c) with a made-up decoder, so that
 * every sample is known, and a heap that can run out. */
#undef malloc /* the command line renames these, for audio_buffer.c */
#undef free

#include "nuno/audio_buffer.h"
#include "nuno/audio_eq.h"
#include "nuno/filesystem.h"
#include "nuno/format_decoder.h"
#include "nuno/platform.h"

#include "unity.h"

#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

/* --- Heap (audio_buffer.c is compiled to use these) ------------------- */

static size_t s_allocations, s_largest, s_limit;

void *test_malloc(size_t size) {
    if (size > s_limit) {
        return NULL;
    }
    s_largest = size > s_largest ? size : s_largest;
    s_allocations++;
    return malloc(size);
}

void test_free(void *data) {
    s_allocations -= (data != NULL);
    free(data);
}

/* --- Decoder ----------------------------------------------------------- */

struct FormatDecoder {
    uint32_t rate, channels;
    size_t at, length;
    float (*sample)(size_t frame, uint32_t channel);
};
static int s_open;

static FormatDecoder *make(uint32_t rate, uint32_t channels, size_t length,
                           float (*sample)(size_t, uint32_t)) {
    FormatDecoder *decoder = malloc(sizeof(*decoder));
    *decoder = (FormatDecoder){ rate, channels, 0, length, sample };
    s_open++;
    return decoder;
}

size_t format_decoder_read(FormatDecoder *d, float *buffer, size_t frames) {
    size_t count = 0;
    for (; count < frames && d->at < d->length; ++count, ++d->at) {
        for (uint32_t c = 0; c < d->channels; ++c) {
            *buffer++ = d->sample(d->at, c);
        }
    }
    return count;
}
void format_decoder_close(FormatDecoder *d) { (void)d; }
void format_decoder_destroy(FormatDecoder *d) { s_open--; free(d); }
void format_decoder_seek(FormatDecoder *d, size_t frame) { d->at = frame; }
size_t format_decoder_get_position(const FormatDecoder *d) { return d->at; }
uint32_t format_decoder_get_channels(const FormatDecoder *d) { return d->channels; }
uint32_t format_decoder_get_sample_rate(const FormatDecoder *d) { return d->rate; }
enum FormatDecoderError format_decoder_get_last_error(const FormatDecoder *d) { (void)d; return FD_ERROR_NONE; }
size_t FileSystem_ReadAudioData(void *buffer, size_t size) { (void)buffer; (void)size; return 0; }
bool FileSystem_Seek(size_t position) { (void)position; return false; }
uint32_t platform_get_time_ms(void) { return 0; }

/* Every 24-bit value that matters: the extremes, then a scattering. */
static int32_t value24(size_t frame, uint32_t channel) {
    static const int32_t edge[] = { 0, 1, -1, 0x7FFFFF, -0x800000, 0x7FFFFE, -0x7FFFFF, 0x400001 };
    size_t i = 2 * frame + channel;
    return i < 8 ? edge[i] : (int32_t)((uint32_t)i * 2654435761u) >> 8;
}
static float noise24(size_t frame, uint32_t channel) {
    return (float)value24(frame, channel) / 8388608.0f;
}
static float ramp(size_t frame, uint32_t channel) {
    return (float)(channel ? -(int32_t)frame : (int32_t)frame) / 8388608.0f;
}
static float loud(size_t frame, uint32_t channel) {
    return ((frame & 1) ? 1.5f : -1.5f) * (channel ? 1.0f : 0.1f + (float)(frame % 100) * 0.01f);
}
static float broken(size_t frame, uint32_t channel) {
    return channel ? INFINITY * (frame & 1 ? 1.0f : -1.0f) : NAN;
}
static float half(size_t frame, uint32_t channel) { (void)frame; (void)channel; return 0.5f; }

static int s_wakes;
static void wake(void) { s_wakes++; }

static FormatDecoder *s_next;
static int s_asked;
static FormatDecoder *next_track(void *context) {
    (void)context;
    FormatDecoder *decoder = s_next;
    s_next = NULL;
    s_asked++;
    return decoder;
}

void setUp(void) {
    s_allocations = s_largest = 0;
    s_limit = SIZE_MAX;
    s_next = NULL;
    s_asked = 0;
    AudioEq_Select(0);
    TEST_ASSERT_TRUE(AudioBuffer_Init());
    AudioBuffer_SetProducerWake(wake);
    AudioBuffer_SetNextTrackProvider(next_track, NULL);
}
void tearDown(void) {
    AudioBuffer_Cleanup();
    TEST_ASSERT_EQUAL_MESSAGE(0, s_allocations, "leaked memory");
    TEST_ASSERT_EQUAL_MESSAGE(0, s_open, "leaked a decoder");
}

/* --- Samples ----------------------------------------------------------- */

static void test_24_bits_come_out_exactly(void) {
    for (uint32_t channels = 1; channels <= 2; ++channels) {
        TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(44100, channels, 100000, noise24)));
        TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
        for (size_t block = 0; block < 40; ++block) {
            const int32_t *data = AudioBuffer_GetBuffer();
            for (size_t i = 0; i < AUDIO_BUFFER_FRAMES; ++i) {
                size_t frame = block * AUDIO_BUFFER_FRAMES + i;
                TEST_ASSERT_EQUAL_INT32(value24(frame, 0) * 256, data[2 * i]);
                TEST_ASSERT_EQUAL_INT32(value24(frame, channels - 1) * 256, data[2 * i + 1]);
            }
            TEST_ASSERT_TRUE(AudioBuffer_Done());
            AudioBuffer_Service();
        }
        AudioBuffer_Flush(true);
    }
}

static void test_attenuation_rounds_and_never_wraps(void) {
    AudioBuffer_SetVolume(37);
    const double gain = (double)(0.37f * 0.37f);
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(44100, 2, 100000, noise24)));
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    for (size_t block = 0; block < 20; ++block) {
        const int32_t *data = AudioBuffer_GetBuffer();
        for (size_t i = 0; i < AUDIO_BUFFER_SIZE; ++i) {
            double exact = value24(block * AUDIO_BUFFER_FRAMES + i / 2, i & 1) * 256.0 * gain;
            double error = fabs(data[i] - exact);
            /* The nearest float, then the nearest integer. */
            TEST_ASSERT_TRUE(error <= 0.51 + fabs(exact) * 0x1p-24);
        }
        AudioBuffer_Done();
        AudioBuffer_Service();
    }
}

static void test_too_loud_is_clamped_and_nonsense_is_silent(void) {
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(44100, 2, 100000, loud)));
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    const int32_t *data = AudioBuffer_GetBuffer();
    for (size_t i = 0; i < AUDIO_BUFFER_SIZE; ++i) {
        TEST_ASSERT_TRUE(((i / 2) & 1) ? data[i] > 0 : data[i] < 0);
    }
    TEST_ASSERT_EQUAL_INT32(INT32_MIN, data[1]);
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, data[3]);

    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(44100, 2, 100000, broken)));
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    data = AudioBuffer_GetBuffer();
    TEST_ASSERT_EQUAL_INT32(0, data[0]);
    TEST_ASSERT_EQUAL_INT32(INT32_MIN, data[1]);
    TEST_ASSERT_EQUAL_INT32(INT32_MAX, data[3]);
}

static void test_surround_is_mixed_down(void) {
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(48000, 6, 5000, half)));
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    const int32_t *data = AudioBuffer_GetBuffer();
    TEST_ASSERT_INT32_WITHIN(256, (int32_t)(0.5 * 5 / 6 * 2147483648.0), data[0]);
    TEST_ASSERT_EQUAL_INT32(data[0], data[AUDIO_BUFFER_SIZE - 1]);
}

/* --- Blocks ------------------------------------------------------------ */

/* Check a block of the ramp and give it back. */
static size_t play_ramp(size_t frame) {
    const int32_t *data = AudioBuffer_GetBuffer();
    for (size_t i = 0; i < AUDIO_BUFFER_FRAMES; ++i, ++frame) {
        TEST_ASSERT_EQUAL_INT32((int32_t)frame * 256, data[2 * i]);
        TEST_ASSERT_EQUAL_INT32((int32_t)frame * -256, data[2 * i + 1]);
    }
    return frame;
}

static void test_time_in_hand_does_not_shrink_with_the_rate(void) {
    static const struct { uint32_t rate; size_t blocks; } cases[] = {
        { 32000, 2 }, { 44100, 2 }, { 48000, 2 }, { 88200, 4 }, { 96000, 4 }, { 176400, 8 }, { 192000, 8 },
    };
    for (size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); ++c) {
        FormatDecoder *decoder = make(cases[c].rate, 2, 1000000, ramp);
        TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(decoder));
        TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
        TEST_ASSERT_EQUAL_UINT(cases[c].blocks * AUDIO_BUFFER_FRAMES, decoder->at);
        TEST_ASSERT_EQUAL_UINT(cases[c].blocks > 2, s_allocations);

        /* The producer sleeps through all but one, then catches up. */
        size_t frame = 0;
        for (int round = 0; round < 5; ++round) {
            for (size_t i = 1; i < cases[c].blocks; ++i) {
                frame = play_ramp(frame);
                TEST_ASSERT_TRUE(AudioBuffer_Done());
            }
            AudioBuffer_Service();
        }
        AudioBuffer_ClearDecoder();
        TEST_ASSERT_EQUAL_UINT(0, s_allocations);
    }
}

static void test_a_late_producer_costs_time_but_no_music(void) {
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(192000, 2, 1000000, ramp)));
    s_limit = 0; /* not even room for more blocks */
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    size_t frame = play_ramp(0);
    TEST_ASSERT_TRUE(AudioBuffer_Done());
    frame = play_ramp(frame);
    int wakes = s_wakes;
    for (int i = 0; i < 3; ++i) { /* the consumer asks again for each half of its ring */
        TEST_ASSERT_FALSE(AudioBuffer_Done());
    }
    TEST_ASSERT_TRUE(s_wakes > wakes);
    TEST_ASSERT_EQUAL(BUFFER_STATE_PLAYING, AudioBuffer_GetState());
    AudioBufferStats stats;
    AudioBuffer_GetBufferStats(&stats);
    TEST_ASSERT_EQUAL_UINT(1, stats.underruns);
    AudioBuffer_Service();
    for (int i = 0; i < 5; ++i) {
        TEST_ASSERT_TRUE(AudioBuffer_Done());
        frame = play_ramp(frame);
        AudioBuffer_Service();
    }
}

static FormatDecoder *empty_track(void *context) {
    (void)context;
    /* Also bound a failing test if the producer never stops asking. */
    return ++s_asked > 10 ? NULL : make(44100, 2, 0, half);
}

static void test_no_progress_in_a_repeating_queue(void) {
    AudioBuffer_SetNextTrackProvider(empty_track, NULL);
    AudioBuffer_SetNextTrackAvailability(true, 3);
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(44100, 2, 0, half)));
    TEST_ASSERT_FALSE(AudioBuffer_StartPlayback());
    TEST_ASSERT_EQUAL(3, s_asked);
    TEST_ASSERT_EQUAL(BUFFER_STATE_END_OF_STREAM, AudioBuffer_GetState());
}

static void test_the_end_is_played_out_and_found_once(void) {
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(192000, 2, 20 * AUDIO_BUFFER_FRAMES + 10, ramp)));
    s_next = make(192000, 2, 10, ramp);
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    size_t heard = 0;
    for (int i = 0; i < 100 && AudioBuffer_GetState() != BUFFER_STATE_END_OF_STREAM; ++i) {
        const int32_t *data = AudioBuffer_GetBuffer();
        for (size_t j = 0; j < AUDIO_BUFFER_FRAMES; ++j) {
            heard += data[2 * j] != 0;
        }
        AudioBuffer_Done();
        AudioBuffer_Service();
    }
    TEST_ASSERT_EQUAL_UINT(20 * AUDIO_BUFFER_FRAMES + 10 - 1 + 10 - 1, heard);
    TEST_ASSERT_EQUAL(BUFFER_STATE_END_OF_STREAM, AudioBuffer_GetState());
    TEST_ASSERT_EQUAL(3, s_asked); /* there is one; there is no other; and once more
                                     * to be sure, for the empty block at the end */
    TEST_ASSERT_FALSE(AudioBuffer_Done());
}

/* --- Two real threads -------------------------------------------------- */

static _Atomic int s_signal;
static _Atomic bool s_stop;
static void signal_producer(void) { atomic_fetch_add(&s_signal, 1); }
static void *producer(void *context) {
    (void)context;
    while (!atomic_load(&s_stop)) {
        if (atomic_exchange(&s_signal, 0)) {
            AudioBuffer_Service();
        } else {
            sched_yield();
        }
    }
    return NULL;
}

static void test_producer_and_consumer_threads(void) {
    AudioBuffer_SetProducerWake(signal_producer);
    atomic_store(&s_stop, false);
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(96000, 2, 8000000, ramp)));
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
    pthread_t thread;
    TEST_ASSERT_EQUAL(0, pthread_create(&thread, NULL, producer, NULL));
    size_t frame = 0;
    bool ok = true;
    for (int i = 0; i < 1500 && ok; ++i) {
        const int32_t *data = AudioBuffer_GetBuffer();
        for (size_t j = 0; j < AUDIO_BUFFER_FRAMES; ++j, ++frame) {
            ok &= data[2 * j] == (int32_t)frame * 256;
        }
        while (!AudioBuffer_Done()) {
            sched_yield();
        }
    }
    atomic_store(&s_stop, true);
    pthread_join(thread, NULL);
    TEST_ASSERT_TRUE(ok);
}

/* --- Crossfade --------------------------------------------------------- */

static void test_crossfade_memory_comes_and_goes(void) {
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(0));
    TEST_ASSERT_EQUAL_UINT(0, s_allocations);
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(1000));
    TEST_ASSERT_EQUAL_UINT(4000, s_largest);
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(2000));
    TEST_ASSERT_EQUAL_UINT(1, s_allocations);
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(0));
    TEST_ASSERT_EQUAL_UINT(0, s_allocations);

    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(1000));
    s_limit = 100000;
    TEST_ASSERT_FALSE(AudioBuffer_SetCrossfadeFrames(4 * 44100));
    TEST_ASSERT_EQUAL_UINT32(0, AudioBuffer_GetCrossfadeFrames());
    TEST_ASSERT_FALSE(AudioBuffer_StartCrossfade());
    TEST_ASSERT_EQUAL_UINT(0, s_allocations);
    s_limit = SIZE_MAX;
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(4 * 44100));
    TEST_ASSERT_EQUAL_UINT32(4 * 44100, AudioBuffer_GetCrossfadeFrames());
}

static void fade_between_halves(void) {
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(5000));
    TEST_ASSERT_TRUE(AudioBuffer_SetDecoder(make(44100, 2, 9000, half)));
    s_next = make(44100, 2, 30000, half);
    TEST_ASSERT_TRUE(AudioBuffer_StartPlayback());
}

static void test_crossfade_mixes_both_tracks(void) {
    fade_between_halves();
    size_t faded = 0;
    for (int block = 0; block < 10; ++block) {
        const int32_t *data = AudioBuffer_GetBuffer();
        for (size_t i = 0; i < AUDIO_BUFFER_FRAMES; ++i) {
            double level = data[2 * i] / 2147483648.0;
            TEST_ASSERT_TRUE(level > 0.4999 && level < 0.7072); /* equal power */
            faded += level > 0.5001;
        }
        AudioBuffer_Done();
        AudioBuffer_Service();
    }
    TEST_ASSERT_TRUE(faded > 4900 && faded <= 5000);
    TEST_ASSERT_EQUAL_UINT32(1, AudioBuffer_GetTrackChangeCount());
}

static void test_crossfade_switched_off_halfway(void) {
    fade_between_halves();
    while (AudioBuffer_GetTrackChangeCount() == 0) {
        AudioBuffer_Done();
        AudioBuffer_Service();
    }
    TEST_ASSERT_FALSE(AudioBuffer_CompleteCrossfade());
    TEST_ASSERT_TRUE(AudioBuffer_SetCrossfadeFrames(0));
    TEST_ASSERT_TRUE(AudioBuffer_CompleteCrossfade());
    TEST_ASSERT_EQUAL_UINT(0, s_allocations);
    TEST_ASSERT_EQUAL(1, s_open);
    for (int block = 0; block < 5; ++block) {
        AudioBuffer_Done();
        AudioBuffer_Service();
    }
    TEST_ASSERT_EQUAL_INT32(1 << 30, AudioBuffer_GetBuffer()[0]);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_24_bits_come_out_exactly);
    RUN_TEST(test_attenuation_rounds_and_never_wraps);
    RUN_TEST(test_too_loud_is_clamped_and_nonsense_is_silent);
    RUN_TEST(test_surround_is_mixed_down);
    RUN_TEST(test_time_in_hand_does_not_shrink_with_the_rate);
    RUN_TEST(test_a_late_producer_costs_time_but_no_music);
    RUN_TEST(test_no_progress_in_a_repeating_queue);
    RUN_TEST(test_the_end_is_played_out_and_found_once);
    RUN_TEST(test_producer_and_consumer_threads);
    RUN_TEST(test_crossfade_memory_comes_and_goes);
    RUN_TEST(test_crossfade_mixes_both_tracks);
    RUN_TEST(test_crossfade_switched_off_halfway);
    return UNITY_END();
}
