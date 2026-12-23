/* Exercise the real producer, DMA ring and codec together. Only I2S, the
 * task wakeup and the physical board are simulated. */
#include "fake_board.h"
#include "unity.h"
#include "FLAC/stream_encoder.h"
#include "nuno/audio_buffer.h"
#include "nuno/audio_i2s.h"
#include "nuno/audio_pipeline.h"
#include "nuno/audio_task.h"
#include "nuno/cs43131.h"
#include "nuno/dma.h"
#include "nuno/format_decoder.h"
#include "nuno/music_catalog.h"
#include "nuno/music_library.h"

#include <stdio.h>
#include <sys/stat.h>

#define MUSIC "nuno_test_stream"
static AudioI2SRefill refill;
static const int32_t *ring;
static size_t half_words;

bool AudioI2S_Init(AudioI2SRefill fn) { refill = fn; return true; }
bool AudioI2S_Start(const int32_t *samples, size_t words) {
    ring = samples;
    half_words = words / 2;
    return true;
}
void AudioI2S_Stop(void) {}
static void wake(void) {}
bool AudioTask_Start(void) { AudioBuffer_SetProducerWake(wake); return true; }

void setUp(void) {
    (void)mkdir(MUSIC, 0755);
    TEST_ASSERT_TRUE(AudioPipeline_Init());
    TEST_ASSERT_TRUE(DMA_Init());
    TEST_ASSERT_TRUE(MusicLibrary_Init(MUSIC));
}
void tearDown(void) {
    g_fake_dac_pdn_timeout = false;
    g_fake_dac_pdn_read_error = false;
    AudioPipeline_Stop();
    AudioBuffer_Cleanup();
    remove(MUSIC "/a.flac");
    remove(MUSIC "/b.flac");
    remove(MUSIC "/c.flac");
    remove(MUSIC "/b.mp3");
    TEST_ASSERT_EQUAL_MESSAGE(0, g_fake_violations, g_fake_violation);
}

static void write_flac_at(const char *path, uint32_t rate) {
    FLAC__StreamEncoder *enc = FLAC__stream_encoder_new();
    TEST_ASSERT_NOT_NULL(enc);
    FLAC__stream_encoder_set_channels(enc, 2);
    FLAC__stream_encoder_set_bits_per_sample(enc, 16);
    FLAC__stream_encoder_set_sample_rate(enc, rate);
    TEST_ASSERT_EQUAL(FLAC__STREAM_ENCODER_INIT_STATUS_OK,
                      FLAC__stream_encoder_init_file(enc, path, NULL, NULL));
    FLAC__int32 pair[] = {1000, -1000};
    for (int i = 0; i < 9000; ++i) {
        TEST_ASSERT_TRUE(FLAC__stream_encoder_process_interleaved(enc, pair, 1));
    }
    TEST_ASSERT_TRUE(FLAC__stream_encoder_finish(enc));
    FLAC__stream_encoder_delete(enc);
}

static void write_flac(void) { write_flac_at(MUSIC "/a.flac", 44100); }

static void test_repeat_rejects_flac_without_audio(void) {
    write_flac();
    /* Retain just the marker and STREAMINFO, still advertising 9000 frames. */
    unsigned char header[42];
    FILE *file = fopen(MUSIC "/a.flac", "rb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_UINT(sizeof(header), fread(header, 1, sizeof(header), file));
    fclose(file);
    header[4] |= 0x80; /* last metadata block */
    file = fopen(MUSIC "/a.flac", "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_UINT(sizeof(header), fwrite(header, 1, sizeof(header), file));
    fclose(file);

    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    FormatDecoder *decoder = format_decoder_create();
    TEST_ASSERT_NOT_NULL(decoder);
    bool opened = format_decoder_open(decoder, MUSIC "/a.flac");
    format_decoder_destroy(decoder);
    TEST_ASSERT_FALSE(opened);
    MusicLibrary_SetRepeat(REPEAT_ONE);
    TEST_ASSERT_FALSE(AudioPipeline_PlayTrack(0));
    MusicLibrary_SetRepeat(REPEAT_ALL);
    TEST_ASSERT_FALSE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_EQUAL(PIPELINE_STATE_STOPPED, AudioPipeline_GetState());
}

static unsigned count_frames(void) {
    unsigned nonzero = 0;
    /* The app can go 250 ms between polls with the display off. */
    for (unsigned i = 0; i < 35; ++i) {
        const int32_t *samples = ring + (i % 2) * half_words;
        for (size_t j = 0; j < half_words; j += 2) {
            nonzero += samples[j] != 0;
        }
        refill(i % 2);
        AudioBuffer_Service();
    }
    return nonzero;
}

static void test_seek_discards_the_old_dma_offset(void) {
    write_flac();
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(AudioPipeline_SeekSeconds(0));
    TEST_ASSERT_EQUAL_UINT(9000, count_frames());

    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(AudioPipeline_Pause());
    TEST_ASSERT_TRUE(AudioPipeline_Seek(100));
    TEST_ASSERT_EQUAL(PIPELINE_STATE_PAUSED, AudioPipeline_GetState());
    TEST_ASSERT_TRUE(AudioPipeline_Play());
    TEST_ASSERT_EQUAL_UINT(8900, count_frames());
}

static void test_last_block_is_not_replayed_while_waiting_for_ui(void) {
    write_flac();
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_EQUAL_UINT(9000, count_frames());
    TEST_ASSERT_EQUAL(BUFFER_STATE_END_OF_STREAM, AudioBuffer_GetState());
    AudioPipeline_HandleEndOfFile();
    TEST_ASSERT_EQUAL(PIPELINE_STATE_STOPPED, AudioPipeline_GetState());
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(ring[0] != 0);
}

static void write_mp3(const char *path) {
    /* Silent MPEG-2 Layer III, 64 kbit/s, 22050 Hz, no padding. */
    const unsigned char frame[208] = {0xff, 0xf3, 0x80, 0};
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    for (int i = 0; i < 40; ++i) {
        TEST_ASSERT_EQUAL_UINT(1, fwrite(frame, sizeof(frame), 1, file));
    }
    fclose(file);
}

/* The DAC cannot run at the rate of these files, but at twice that. */
static void test_slow_file_plays_at_a_rate_the_dac_has(void) {
    write_flac_at(MUSIC "/a.flac", 48000);
    write_mp3(MUSIC "/b.mp3");
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_FALSE(CS43131_SupportsRate(22050));
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_EQUAL(PIPELINE_STATE_PLAYING, AudioPipeline_GetState());
    const FormatDecoder *decoder = AudioBuffer_GetDecoder();
    TEST_ASSERT_EQUAL_UINT32(44100, format_decoder_get_sample_rate(decoder));
    TEST_ASSERT_EQUAL_UINT64(40 * 576 * 2, format_decoder_get_length(decoder));
    TEST_ASSERT_TRUE(CS43131_IsPoweredUp());
}

static void test_song_after_ones_that_the_dac_cannot_play(void) {
    write_flac();
    write_flac_at(MUSIC "/b.flac", 37800);
    write_flac_at(MUSIC "/c.flac", 37800);
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_EQUAL_UINT(3, MusicLibrary_GetTrackCount());
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_FALSE(CS43131_SupportsRate(37800));
    TEST_ASSERT_FALSE(AudioPipeline_Skip());
    TEST_ASSERT_EQUAL(PIPELINE_STATE_STOPPED, AudioPipeline_GetState());
    TEST_ASSERT_NULL(AudioBuffer_GetDecoder());
    TEST_ASSERT_FALSE(CS43131_IsPoweredUp());
    TEST_ASSERT_FALSE(AudioPipeline_PlayTrack(2));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(CS43131_IsPoweredUp());
    TEST_ASSERT_EQUAL_UINT32(44100, format_decoder_get_sample_rate(AudioBuffer_GetDecoder()));
}

static void test_dac_reinitializes_on_resume_after_failed_power_down(void) {
    write_flac();
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    g_fake_dac_pdn_timeout = true;
    TEST_ASSERT_FALSE(AudioPipeline_Pause());
    TEST_ASSERT_FALSE(CS43131_IsPoweredUp());
    g_fake_dac_pdn_timeout = false;
    TEST_ASSERT_TRUE(AudioPipeline_Play());
    TEST_ASSERT_TRUE(CS43131_IsPoweredUp());

    g_fake_dac_pdn_read_error = true;
    TEST_ASSERT_FALSE(AudioPipeline_Stop());
    TEST_ASSERT_NULL(AudioBuffer_GetDecoder());
    g_fake_dac_pdn_read_error = false;
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(CS43131_IsPoweredUp());
}

static void test_failed_power_down_does_not_cost_the_next_song(void) {
    write_flac();
    write_flac_at(MUSIC "/b.flac", 48000);
    write_flac_at(MUSIC "/c.flac", 48000);
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    g_fake_dac_pdn_timeout = true;
    MusicList songs = MusicCatalog_List(MUSIC_LIST_TRACKS);
    for (size_t i = 0; i < 4; ++i) { /* chosen from the menu, at either rate */
        TEST_ASSERT_TRUE(AudioPipeline_PlayList(&songs, i % 2));
        TEST_ASSERT_EQUAL_UINT(i % 2, MusicLibrary_GetCurrentIndex());
        TEST_ASSERT_TRUE(CS43131_IsPoweredUp());
    }
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    AudioPipeline_HandleEndOfFile(); /* reached by itself */
    TEST_ASSERT_EQUAL(PIPELINE_STATE_PLAYING, AudioPipeline_GetState());
    TEST_ASSERT_EQUAL_UINT(1, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_TRUE(CS43131_IsPoweredUp());
}

int main(void) {
    Fake_Reset();
    UNITY_BEGIN();
    RUN_TEST(test_repeat_rejects_flac_without_audio);
    RUN_TEST(test_seek_discards_the_old_dma_offset);
    RUN_TEST(test_last_block_is_not_replayed_while_waiting_for_ui);
    RUN_TEST(test_slow_file_plays_at_a_rate_the_dac_has);
    RUN_TEST(test_song_after_ones_that_the_dac_cannot_play);
    RUN_TEST(test_dac_reinitializes_on_resume_after_failed_power_down);
    RUN_TEST(test_failed_power_down_does_not_cost_the_next_song);
    return UNITY_END();
}
