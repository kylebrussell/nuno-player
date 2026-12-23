#define _GNU_SOURCE /* RTLD_NEXT */
#include "unity.h"

#include "FLAC/stream_encoder.h"
#include "nuno/audio_buffer.h"
#include "nuno/audio_codec.h"
#include "nuno/audio_pipeline.h"
#include "nuno/dma.h"
#include "nuno/format_decoder.h"
#include "nuno/filesystem.h"
#include "nuno/music_catalog.h"
#include "nuno/music_library.h"

#include <dlfcn.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include <sys/stat.h>

/* Three short tracks written at start-up: two at 44.1 kHz, then one at 48 kHz.
 * They have no tags, so they are listed by file name. */
#define MUSIC "nuno_test_playback"

/* --- Transport and codec that enforce the hardware's rules ------------ */

static bool s_streaming, s_powered, s_hardware_volume;
static bool s_fail_start, s_reject_rate;
static uint32_t s_dma_rate, s_codec_rate;
static uint8_t s_codec_volume;
static int s_unsafe_switches;

bool DMA_Init(void) { return true; }
bool DMA_Reconfigure(uint32_t rate, uint8_t bits) {
    (void)bits;
    s_unsafe_switches += s_streaming;
    s_dma_rate = rate;
    return true;
}
bool DMA_StartTransfer(void *data, size_t len) {
    (void)data;
    (void)len;
    s_streaming = !s_fail_start;
    return s_streaming;
}
void DMA_StopTransfer(void) { s_streaming = false; }
void DMA_PauseTransfer(void) { s_streaming = false; }
bool AudioCodec_Init(uint32_t rate, uint8_t bits) {
    (void)bits;
    if (s_reject_rate) {
        return false;
    }
    s_codec_rate = rate;
    return true;
}
bool AudioCodec_PowerUp(void) { s_powered = true; return true; }
bool AudioCodec_PowerDown(void) { s_powered = false; return true; }
bool AudioCodec_SetVolume(uint8_t percent) { s_codec_volume = percent; return true; }
bool AudioCodec_HasHardwareVolume(void) { return s_hardware_volume; }
uint32_t platform_get_time_ms(void) { return 0; }
void platform_delay_ms(uint32_t ms) { (void)ms; }

static void wake(void) {}

/* Closing a file twice goes unnoticed on macOS but not on the device, where the
 * second close can hit a file opened since. So count: this one is found before
 * the C library's, by the decoder and libFLAC too. */
static int s_closes;
int fclose(FILE *file) {
    int (*real)(FILE *);
    *(void **)&real = dlsym(RTLD_NEXT, "fclose");
    ++s_closes;
    return real(file);
}

static void write_track(const char *name, unsigned rate, unsigned frames, int level) {
    FLAC__StreamEncoder *encoder = FLAC__stream_encoder_new();
    FLAC__stream_encoder_set_channels(encoder, 2);
    FLAC__stream_encoder_set_bits_per_sample(encoder, 16);
    FLAC__stream_encoder_set_sample_rate(encoder, rate);
    TEST_ASSERT_EQUAL(FLAC__STREAM_ENCODER_INIT_STATUS_OK,
                      FLAC__stream_encoder_init_file(encoder, name, NULL, NULL));
    for (unsigned i = 0; i < frames; ++i) {
        FLAC__int32 pair[2] = { level, -level };
        FLAC__stream_encoder_process_interleaved(encoder, pair, 1);
    }
    TEST_ASSERT_TRUE(FLAC__stream_encoder_finish(encoder));
    FLAC__stream_encoder_delete(encoder);
}

/* The 16-bit level a block starts at. Nothing may be added below it. */
static int32_t play_block(void) {
    int32_t first = AudioBuffer_GetBuffer()[0];
    TEST_ASSERT_EQUAL_HEX32(0, first & 0xFFFF);
    AudioBuffer_Done();
    AudioBuffer_Service();
    return first / 65536;
}

void setUp(void) {
    s_streaming = s_powered = s_hardware_volume = false;
    s_fail_start = s_reject_rate = false;
    s_unsafe_switches = 0;
    s_codec_volume = 0;
    TEST_ASSERT_TRUE(AudioPipeline_Init());
    TEST_ASSERT_TRUE(MusicLibrary_Init(MUSIC));
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_EQUAL_UINT(3, MusicLibrary_GetTrackCount());
    MusicLibrary_SetShuffle(SHUFFLE_OFF);
    MusicLibrary_SetRepeat(REPEAT_OFF);
    AudioBuffer_SetProducerWake(wake);
}
void tearDown(void) {
    AudioPipeline_Stop();
    AudioBuffer_Cleanup();
    TEST_ASSERT_EQUAL(0, s_unsafe_switches);
}

static void test_volume_is_applied_once(void) {
    s_hardware_volume = true;
    TEST_ASSERT_TRUE(AudioPipeline_SetVolume(40));
    TEST_ASSERT_EQUAL_UINT8(40, s_codec_volume);
    TEST_ASSERT_EQUAL_UINT8(100, AudioBuffer_GetVolume());
    TEST_ASSERT_EQUAL_UINT8(40, AudioPipeline_GetVolume());
    s_hardware_volume = false;
    s_codec_volume = 0;
    TEST_ASSERT_TRUE(AudioPipeline_SetVolume(70));
    TEST_ASSERT_EQUAL_UINT8(0, s_codec_volume);
    TEST_ASSERT_EQUAL_UINT8(70, AudioBuffer_GetVolume());
}

static void test_mute_is_effective_from_the_first_block(void) {
    TEST_ASSERT_TRUE(AudioPipeline_SetVolume(0));
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    for (int i = 0; i < 4; ++i) {
        TEST_ASSERT_EQUAL_INT32(0, play_block());
    }
    /* Changes during playback still ramp, after the already queued blocks. */
    TEST_ASSERT_TRUE(AudioPipeline_SetVolume(100));
    TEST_ASSERT_EQUAL_INT32(0, play_block());
    TEST_ASSERT_EQUAL_INT32(0, play_block());
    TEST_ASSERT_EQUAL_INT32(500, play_block()); /* track B at quarter gain */
}

static void test_skip_restarts_the_stream_on_the_new_track(void) {
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_EQUAL_INT32(1000, play_block());
    AudioBuffer_Done(); /* leaves a refill of the old track pending */
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_TRUE(s_streaming);

    AudioBufferStats before, after;
    AudioBuffer_GetBufferStats(&before);
    AudioBuffer_Service(); /* must not overwrite the new track's first block */
    AudioBuffer_GetBufferStats(&after);
    TEST_ASSERT_EQUAL_UINT(before.total_samples, after.total_samples);
    TEST_ASSERT_EQUAL_INT32(2000, play_block());
}

static void test_skip_to_another_rate_reconfigures_everything(void) {
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(1));
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_EQUAL_UINT32(48000, s_dma_rate);
    TEST_ASSERT_EQUAL_UINT32(48000, s_codec_rate);
    TEST_ASSERT_TRUE(s_streaming);
    TEST_ASSERT_EQUAL_INT32(3000, play_block());
}

static void test_skip_while_paused_stays_paused(void) {
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(AudioPipeline_Pause());
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_FALSE(s_streaming);
    TEST_ASSERT_TRUE(AudioPipeline_Play());
    TEST_ASSERT_EQUAL_INT32(2000, play_block());
}

static void test_recover_after_partial_reconfigure_or_failed_start(void) {
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(1));
    AudioPipelineConfig config = { .sample_rate = 48000u, .bit_depth = 16u };
    TEST_ASSERT_FALSE(AudioPipeline_Configure(&config));
    TEST_ASSERT_TRUE(s_streaming);
    TEST_ASSERT_EQUAL_UINT32(44100, s_codec_rate);
    s_reject_rate = true;
    TEST_ASSERT_FALSE(AudioPipeline_Skip());
    TEST_ASSERT_FALSE(s_streaming);
    TEST_ASSERT_EQUAL_UINT32(48000, s_dma_rate);
    TEST_ASSERT_EQUAL_UINT32(44100, s_codec_rate);

    s_reject_rate = false;
    s_fail_start = true;
    TEST_ASSERT_FALSE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_EQUAL_UINT32(44100, s_dma_rate);
    TEST_ASSERT_FALSE(s_powered);
    TEST_ASSERT_NULL(AudioBuffer_GetDecoder());

    s_fail_start = false;
    TEST_ASSERT_TRUE(AudioPipeline_Play());
    TEST_ASSERT_EQUAL_INT32(1000, play_block());
}

static void test_library_plays_through_gaplessly_then_across_a_rate_change(void) {
    bool heard_b = false;
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    for (int i = 0; i < 40 && AudioBuffer_GetState() != BUFFER_STATE_END_OF_STREAM; ++i) {
        int32_t level = play_block();
        heard_b |= level == 2000;
        TEST_ASSERT_TRUE_MESSAGE(level < 2900, "48 kHz track played at 44.1 kHz");
    }
    TEST_ASSERT_TRUE(heard_b);
    TEST_ASSERT_EQUAL(BUFFER_STATE_END_OF_STREAM, AudioBuffer_GetState());
    TEST_ASSERT_EQUAL_UINT(1, MusicLibrary_GetCurrentIndex());

    AudioPipeline_HandleEndOfFile();
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_UINT32(48000, s_codec_rate);
    TEST_ASSERT_EQUAL(PIPELINE_STATE_PLAYING, AudioPipeline_GetState());
    TEST_ASSERT_TRUE(s_streaming);

    for (int i = 0; i < 40 && AudioBuffer_GetState() != BUFFER_STATE_END_OF_STREAM; ++i) {
        play_block();
    }
    AudioPipeline_HandleEndOfFile(); /* end of the library */
    TEST_ASSERT_EQUAL(PIPELINE_STATE_STOPPED, AudioPipeline_GetState());
    TEST_ASSERT_FALSE(s_streaming);
    TEST_ASSERT_FALSE(s_powered);
    TEST_ASSERT_TRUE(AudioPipeline_IsEndOfPlaylistReached());
}

static void test_elapsed_time_belongs_to_the_track(void) {
    write_track(MUSIC "/nuno_test_d.flac", 44100, 44100 * 5 / 2, 500);
    write_track(MUSIC "/nuno_test_e.flac", 44100, 44100 * 5 / 2, 700);
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));

    /* a, b, c, d, e */
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(3));
    TEST_ASSERT_EQUAL_UINT32(3, MusicLibrary_GetCurrentTrack()->duration_seconds);
    TEST_ASSERT_EQUAL_UINT32(0, AudioBuffer_GetTrackSeconds());
    uint32_t highest = 0;
    int blocks = 0;
    while (MusicLibrary_GetCurrentIndex() == 3 && blocks++ < 200) {
        uint32_t seconds = AudioBuffer_GetTrackSeconds();
        TEST_ASSERT_TRUE(seconds >= highest);
        highest = seconds;
        play_block();
    }
    TEST_ASSERT_EQUAL_UINT32(2, highest);
    TEST_ASSERT_EQUAL_UINT(4, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_UINT32(0, AudioBuffer_GetTrackSeconds());
    remove(MUSIC "/nuno_test_d.flac");
    remove(MUSIC "/nuno_test_e.flac");
}

/* A list becomes the queue, and what follows it in the library does not play. */
static void test_queue_is_the_list_played_from(void) {
    MusicList list = MusicCatalog_List(MUSIC_LIST_TRACKS);
    list.first = 1;
    list.count = 1;
    TEST_ASSERT_FALSE(AudioPipeline_PlayList(&list, 1));
    TEST_ASSERT_TRUE(AudioPipeline_PlayList(&list, 0));
    TEST_ASSERT_EQUAL_INT32(2000, play_block());
    TEST_ASSERT_FALSE(AudioPipeline_Skip());
    TEST_ASSERT_FALSE(AudioPipeline_Previous());
    TEST_ASSERT_TRUE(s_streaming);
}

/* Play to the end of what fits together, then go on as the player does. */
static void play_out(void) {
    size_t start = MusicLibrary_GetCurrentIndex();
    for (int i = 0; i < 400 && AudioBuffer_GetState() != BUFFER_STATE_END_OF_STREAM; ++i) {
        play_block();
        if (MusicLibrary_GetCurrentIndex() != start) return;
    }
    AudioPipeline_HandleEndOfFile();
}

static void test_repeat_one(void) {
    MusicLibrary_SetRepeat(REPEAT_ONE);
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(1));
    for (int i = 0; i < 60; ++i) { /* several times over, without a gap */
        TEST_ASSERT_EQUAL_INT32(2000, play_block());
        TEST_ASSERT_EQUAL(BUFFER_STATE_PLAYING, AudioBuffer_GetState());
    }
    TEST_ASSERT_EQUAL_UINT(1, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_TRUE(AudioPipeline_Skip()); /* the button still moves on */
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetCurrentIndex());
}

static void test_repeat_all(void) {
    MusicLibrary_SetRepeat(REPEAT_ALL);
    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(2));
    play_out();
    TEST_ASSERT_EQUAL_UINT(0, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_UINT32(44100, s_codec_rate);
    TEST_ASSERT_TRUE(s_streaming);
    TEST_ASSERT_TRUE(AudioPipeline_Previous());
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_EQUAL_UINT(0, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_FALSE(AudioPipeline_IsEndOfPlaylistReached());
}

/* Twelve albums of three songs each. */
#define ALBUMS 12u
static void make_albums(void) {
    char path[100];
    for (unsigned i = 0; i < 3u * ALBUMS; ++i) {
        snprintf(path, sizeof(path), MUSIC "/album %02u", i / 3u);
        (void)mkdir(path, 0755);
        snprintf(path, sizeof(path), MUSIC "/album %02u/%u.flac", i / 3u, i % 3u);
        write_track(path, 44100, 10, 100);
    }
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_EQUAL_UINT(3u * ALBUMS + 3u, MusicLibrary_GetTrackCount());
}
static void remove_albums(void) {
    char path[100];
    for (unsigned i = 0; i < 3u * ALBUMS; ++i) {
        snprintf(path, sizeof(path), MUSIC "/album %02u/%u.flac", i / 3u, i % 3u);
        remove(path);
        if (i % 3u == 2u) {
            *strrchr(path, '/') = '\0';
            remove(path);
        }
    }
}

/* The songs of the queue from the current one on. */
static size_t collect(size_t *songs) {
    size_t count = 0;
    do {
        songs[count++] = MusicLibrary_GetCurrentSong();
    } while (MusicLibrary_OpenNextTrack());
    return count;
}

static void test_shuffle_songs(void) {
    make_albums();
    MusicList all = MusicCatalog_List(MUSIC_LIST_TRACKS);
    size_t orders[2][3u * ALBUMS + 3u];
    MusicLibrary_SetShuffle(SHUFFLE_SONGS);
    for (int round = 0; round < 2; ++round) {
        TEST_ASSERT_TRUE(MusicLibrary_OpenTrack(MusicLibrary_SetQueue(&all, 7)));
        TEST_ASSERT_EQUAL_UINT(7, MusicLibrary_GetCurrentSong()); /* the chosen one first */
        TEST_ASSERT_EQUAL_UINT(all.count, collect(orders[round]));
        bool seen[3u * ALBUMS + 3u] = { false };
        size_t moved = 0;
        for (size_t i = 0; i < all.count; ++i) {
            TEST_ASSERT_FALSE_MESSAGE(seen[orders[round][i]], "a song twice");
            seen[orders[round][i]] = true;
            moved += orders[round][i] != i;
        }
        TEST_ASSERT_GREATER_THAN(25, moved);
    }
    TEST_ASSERT_TRUE(memcmp(orders[0], orders[1], sizeof(orders[0])) != 0);

    /* Off again: the usual order, going on from the same song. */
    size_t song = MusicLibrary_GetCurrentSong();
    MusicLibrary_SetShuffle(SHUFFLE_OFF);
    TEST_ASSERT_EQUAL_UINT(song, MusicLibrary_GetCurrentSong());
    TEST_ASSERT_EQUAL_UINT(song, MusicLibrary_GetCurrentIndex());
    remove_albums();
}

static void test_shuffle_albums(void) {
    make_albums();
    MusicList all = MusicCatalog_List(MUSIC_LIST_TRACKS);
    MusicLibrary_SetShuffle(SHUFFLE_ALBUMS);
    TEST_ASSERT_TRUE(MusicLibrary_OpenTrack(MusicLibrary_SetQueue(&all, 10)));
    TEST_ASSERT_EQUAL_UINT(10, MusicLibrary_GetCurrentSong());
    size_t songs[3u * ALBUMS + 3u];
    while (MusicLibrary_OpenPreviousTrack()) {
    }
    TEST_ASSERT_EQUAL_UINT(all.count, collect(songs));
    TEST_ASSERT_EQUAL_UINT(MusicCatalog_Album(10), MusicCatalog_Album(songs[0]));
    size_t changes = 0, in_order = 0;
    for (size_t i = 1; i < all.count; ++i) {
        if (MusicCatalog_Album(songs[i]) == MusicCatalog_Album(songs[i - 1])) {
            TEST_ASSERT_EQUAL_UINT(songs[i - 1] + 1u, songs[i]);
        } else {
            changes++;
            in_order += songs[i] == songs[i - 1] + 1u;
        }
    }
    TEST_ASSERT_EQUAL_UINT(ALBUMS, changes); /* and the loose files */
    TEST_ASSERT_LESS_THAN(6, in_order);
    remove_albums();
}

static void test_cue_waits_for_play(void) {
    write_track(MUSIC "/nuno_test_long.flac", 48000, 48000 * 6, 1500);
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    MusicList all = MusicCatalog_List(MUSIC_LIST_TRACKS);
    TEST_ASSERT_FALSE(AudioPipeline_CueList(&all, all.count, 0));
    TEST_ASSERT_TRUE(AudioPipeline_CueList(&all, 3, 4));
    TEST_ASSERT_FALSE(s_streaming || s_powered);
    TEST_ASSERT_EQUAL_UINT(3, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_UINT32(4, AudioBuffer_GetTrackSeconds());
    TEST_ASSERT_TRUE(AudioPipeline_Play());
    TEST_ASSERT_TRUE(s_streaming);
    TEST_ASSERT_EQUAL_UINT32(48000, s_codec_rate);
    TEST_ASSERT_EQUAL_INT32(1500, play_block());
    int blocks = 0;
    while (AudioBuffer_GetState() != BUFFER_STATE_END_OF_STREAM && blocks < 400) {
        play_block();
        blocks++;
    }
    TEST_ASSERT_EQUAL_UINT32(6, AudioBuffer_GetTrackSeconds());
    TEST_ASSERT_LESS_THAN(200, blocks); /* only the last two seconds */
    TEST_ASSERT_TRUE(AudioPipeline_SeekSeconds(1));
    TEST_ASSERT_EQUAL_UINT32(1, AudioBuffer_GetTrackSeconds());
    remove(MUSIC "/nuno_test_long.flac");
}

static void damage(const char *path) {
    FILE *file = fopen(path, "wb");
    fputs("this is not audio at all, whatever the name says", file);
    fclose(file);
}

static void test_damaged_files_are_passed_over(void) {
    damage(MUSIC "/nuno_test_a2.mp3");
    damage(MUSIC "/nuno_test_b2.flac");
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_EQUAL_UINT(5, MusicLibrary_GetTrackCount());

    TEST_ASSERT_FALSE(AudioPipeline_PlayTrack(1));
    TEST_ASSERT_FALSE(s_streaming);

    TEST_ASSERT_TRUE(AudioPipeline_PlayTrack(0));
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_INT32(2000, play_block());
    TEST_ASSERT_TRUE(AudioPipeline_Previous());
    TEST_ASSERT_EQUAL_UINT(0, MusicLibrary_GetCurrentIndex());

    /* The same when playing straight through, up to the change of rate. */
    for (int i = 0; i < 40 && AudioBuffer_GetState() != BUFFER_STATE_END_OF_STREAM; ++i) {
        play_block();
    }
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetCurrentIndex());
    AudioPipeline_HandleEndOfFile();
    TEST_ASSERT_EQUAL_UINT(4, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_INT32(3000, play_block());
    remove(MUSIC "/nuno_test_a2.mp3");
    remove(MUSIC "/nuno_test_b2.flac");
}

/* An MP3 with a megabyte of cover art in front of the audio. */
static void test_mp3_behind_a_large_tag(void) {
    FILE *in = fopen(NUNO_TEST_MP3, "rb"), *out = fopen("nuno_test_tagged.mp3", "wb");
    TEST_ASSERT_TRUE(in && out);
    static uint8_t block[65536];
    const uint8_t header[10] = { 'I', 'D', '3', 3, 0, 0, 0, 0x40, 0, 0 }; /* 1 MiB */
    fwrite(header, 1, sizeof(header), out);
    memset(block, 0xFF, sizeof(block));
    for (int i = 0; i < 16; ++i) fwrite(block, 1, sizeof(block), out);
    for (int i = 0; i < 8; ++i) fwrite(block, 1, fread(block, 1, sizeof(block), in), out);
    fclose(in);
    fclose(out);

    static float plain[4096 * 2], tagged[4096 * 2];
    const char *const paths[2] = { NUNO_TEST_MP3, "nuno_test_tagged.mp3" };
    float *const samples[2] = { plain, tagged };
    for (int i = 0; i < 2; ++i) {
        FormatDecoder *decoder = format_decoder_create();
        TEST_ASSERT_TRUE(format_decoder_open(decoder, paths[i]));
        TEST_ASSERT_EQUAL(4096, format_decoder_read(decoder, samples[i], 4096));
        TEST_ASSERT_EQUAL(4096, format_decoder_get_position(decoder));
        format_decoder_seek(decoder, 0);
        TEST_ASSERT_EQUAL(4096, format_decoder_read(decoder, samples[i], 4096));
        format_decoder_destroy(decoder);
    }
    TEST_ASSERT_EQUAL_MEMORY(plain, tagged, sizeof(plain));
    remove("nuno_test_tagged.mp3");
}

/* A 320 kbps file sampled at 48 kHz: 299.544 s according to its headers. */
static void test_mp3_decodes_to_its_full_length(void) {
    static float block[2048 * 2];
    FormatDecoder *decoder = format_decoder_create();
    TEST_ASSERT_TRUE(format_decoder_open(decoder, NUNO_TEST_MP3));
    size_t frames = 0, count;
    while ((count = format_decoder_read(decoder, block, 2048)) > 0) {
        frames += count;
    }
    double seconds = (double)frames / format_decoder_get_sample_rate(decoder);
    format_decoder_close(decoder);
    format_decoder_destroy(decoder);
    TEST_ASSERT_INT_WITHIN(1, 300, (int)(seconds + 0.5));
}

static void test_play_after_decoder_failure_stays_silent(void) {
    const char *bad = MUSIC "/nuno_test_0.mp3";
    damage(bad);
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    MusicList list = MusicCatalog_List(MUSIC_LIST_TRACKS);
    TEST_ASSERT_FALSE(AudioPipeline_PlayList(&list, 0));
    TEST_ASSERT_FALSE(AudioPipeline_Seek(0));
    bool started = AudioPipeline_Play();
    remove(bad);
    TEST_ASSERT_FALSE(started);
    TEST_ASSERT_FALSE(s_streaming);
    TEST_ASSERT_FALSE(s_powered);
    TEST_ASSERT_NULL(AudioBuffer_GetDecoder());
}

static void test_flac_files_are_closed_once(void) {
    const char *bad = "nuno_test_truncated.flac";
    FILE *file = fopen(bad, "wb");
    TEST_ASSERT_NOT_NULL(file);
    /* FLAC signature and STREAMINFO header, missing its 34-byte payload. */
    const uint8_t header[] = {'f', 'L', 'a', 'C', 0x80, 0, 0, 34};
    TEST_ASSERT_EQUAL_UINT(1, fwrite(header, sizeof(header), 1, file));
    fclose(file);
    FormatDecoder *decoder = format_decoder_create();
    TEST_ASSERT_NOT_NULL(decoder);
    s_closes = 0;
    bool opened = format_decoder_open(decoder, bad);
    remove(bad);
    TEST_ASSERT_FALSE(opened);
    TEST_ASSERT_EQUAL(1, s_closes);

    s_closes = 0;
    TEST_ASSERT_TRUE(format_decoder_open(decoder, MUSIC "/nuno_test_a.flac"));
    TEST_ASSERT_EQUAL(0, s_closes);
    format_decoder_close(decoder);
    TEST_ASSERT_EQUAL(1, s_closes);
    format_decoder_destroy(decoder);
    TEST_ASSERT_EQUAL(1, s_closes);
}

static void test_remount_discards_a_preloaded_song(void) {
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_TRUE(AudioPipeline_Skip());
    TEST_ASSERT_EQUAL(PIPELINE_STATE_STOPPED, AudioPipeline_GetState());
    TEST_ASSERT_EQUAL_UINT(1, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_TRUE(AudioPipeline_Stop());
    TEST_ASSERT_NULL(AudioBuffer_GetDecoder());
    TEST_ASSERT_EQUAL(BUFFER_STATE_EMPTY, AudioBuffer_GetState());
    FileSystem_CloseFile();
    MusicLibrary_Clear();
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(AudioPipeline_Play());
    TEST_ASSERT_EQUAL_UINT(0, MusicLibrary_GetCurrentIndex());
    TEST_ASSERT_EQUAL_INT32(1000, play_block());
}

int main(void) {
    UNITY_BEGIN();
    (void)mkdir(MUSIC, 0755);
    write_track(MUSIC "/nuno_test_a.flac", 44100, 9000, 1000);
    write_track(MUSIC "/nuno_test_b.flac", 44100, 9000, 2000);
    write_track(MUSIC "/nuno_test_c.flac", 48000, 9000, 3000);
    RUN_TEST(test_volume_is_applied_once);
    RUN_TEST(test_mute_is_effective_from_the_first_block);
    RUN_TEST(test_skip_restarts_the_stream_on_the_new_track);
    RUN_TEST(test_skip_to_another_rate_reconfigures_everything);
    RUN_TEST(test_skip_while_paused_stays_paused);
    RUN_TEST(test_recover_after_partial_reconfigure_or_failed_start);
    RUN_TEST(test_library_plays_through_gaplessly_then_across_a_rate_change);
    RUN_TEST(test_elapsed_time_belongs_to_the_track);
    RUN_TEST(test_queue_is_the_list_played_from);
    RUN_TEST(test_repeat_one);
    RUN_TEST(test_repeat_all);
    RUN_TEST(test_shuffle_songs);
    RUN_TEST(test_shuffle_albums);
    RUN_TEST(test_cue_waits_for_play);
    RUN_TEST(test_damaged_files_are_passed_over);
    RUN_TEST(test_mp3_behind_a_large_tag);
    RUN_TEST(test_mp3_decodes_to_its_full_length);
    RUN_TEST(test_play_after_decoder_failure_stays_silent);
    RUN_TEST(test_flac_files_are_closed_once);
    RUN_TEST(test_remount_discards_a_preloaded_song);
    return UNITY_END();
}
