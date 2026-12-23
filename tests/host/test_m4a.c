/* M4A files: the container in all its variations, Apple Lossless and AAC. */
#include "make_m4a.h"
#include "nuno/format_decoder.h"

#include <math.h>

#define FILE_NAME "nuno_test_m4a.tmp"

static FormatDecoder *decoder;
void setUp(void) { decoder = format_decoder_create(); }
void tearDown(void) {
    format_decoder_destroy(decoder);
    remove(FILE_NAME);
}

static float *read_file(size_t *frames) {
    if (!format_decoder_open(decoder, FILE_NAME)) {
        TEST_FAIL_MESSAGE("does not open");
    }
    const uint32_t channels = format_decoder_get_channels(decoder);
    const size_t length = (size_t)format_decoder_get_length(decoder);
    float *all = malloc((length + 1000u) * channels * sizeof(float));
    size_t got;
    *frames = 0u;
    while (*frames < length + 1u &&
           (got = format_decoder_read(decoder, all + *frames * channels, 1u + *frames % 777u)) > 0u) {
        *frames += got;
    }
    TEST_ASSERT_EQUAL_UINT(length, *frames);
    TEST_ASSERT_EQUAL_UINT(length, format_decoder_get_position(decoder));
    return all;
}

/* `error` is how far off samples can be; 0 for lossless. */
static void check_seeks(const float *all, size_t frames, float error) {
    const uint32_t channels = format_decoder_get_channels(decoder);
    float after[600 * 2];
    const size_t places[] = { frames / 2u, 1u, frames - 1u, frames / 3u, 0u, frames * 9u / 10u };
    for (size_t i = 0u; i < sizeof(places) / sizeof(places[0]); ++i) {
        size_t wanted = frames - places[i] < 600u ? frames - places[i] : 600u;
        format_decoder_seek(decoder, places[i]);
        TEST_ASSERT_EQUAL(FD_ERROR_NONE, format_decoder_get_last_error(decoder));
        TEST_ASSERT_EQUAL_UINT(wanted, format_decoder_read(decoder, after, wanted));
        for (size_t k = 0u; k < wanted * channels; ++k) {
            TEST_ASSERT_TRUE(fabsf(after[k] - all[places[i] * channels + k]) <= error);
        }
    }
    format_decoder_seek(decoder, frames);
    TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, after, 600u));
}

/* What alac_data holds. */
static float triangle(unsigned frame, unsigned channel) {
    int32_t t = (int32_t)((frame * (97u + 31u * channel)) & 0xFFFFu);
    return (float)((t < 32768 ? t : 65535 - t) - 16384) / 32768.0f;
}

static void check_triangle(void) {
    size_t frames;
    float *all = read_file(&frames);
    TEST_ASSERT_EQUAL(AUDIO_FORMAT_ALAC, format_decoder_get_format_type(decoder));
    TEST_ASSERT_EQUAL_UINT(10000u, frames);
    for (unsigned i = 0u; i < 2u * frames; ++i) {
        TEST_ASSERT_TRUE(all[i] == triangle(i / 2u, i % 2u));
    }
    check_seeks(all, frames, 0.0f);
    free(all);
}

static void test_ways_to_store_it(void) {
    static const M4aOptions options[] = {
        { .content = M4A_ALAC },
        { .content = M4A_ALAC, .moov_last = true },
        { .content = M4A_ALAC, .long_offsets = true },
        { .content = M4A_ALAC, .version_1 = true, .edit_list = true },
        { .content = M4A_ALAC, .other_tracks = true, .moov_last = true, .long_offsets = true },
        { .content = M4A_ALAC, .quicktime = true },
        { .content = M4A_ALAC, .edit_list = true, .movie_timescale = 600u },
    };
    for (size_t i = 0u; i < sizeof(options) / sizeof(options[0]); ++i) {
        printf("  variation %zu\n", i);
        write_m4a_file(FILE_NAME, &options[i]);
        check_triangle();
    }
}

/* Many packets, so that all the tables are longer than what is read of them at a
 * time; at every depth. */
static void test_long_lossless_files(void) {
    static const struct { unsigned rate, bits, channels, packet_frames; } kinds[] = {
        { 44100, 16, 2, 100 }, { 192000, 24, 2, 100 }, { 48000, 20, 1, 100 }, { 96000, 32, 2, 100 },
        { 44100, 24, 1, 4096 },
    };
    for (size_t k = 0u; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        const unsigned channels = kinds[k].channels, bits = kinds[k].bits;
        write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_PLAIN, .rate = kinds[k].rate, .bits = bits,
                                                 .channels = channels, .frames = 60050u,
                                                 .packet_frames = kinds[k].packet_frames });
        size_t frames;
        float *all = read_file(&frames);
        TEST_ASSERT_EQUAL_UINT(60050u, frames);
        TEST_ASSERT_EQUAL_UINT32(kinds[k].rate, format_decoder_get_sample_rate(decoder));
        for (unsigned i = 0u; i < frames * channels; ++i) {
            int32_t value = numbered(i / channels, i % channels) & (int32_t)(0xFFFFFFFFu << (32u - bits));
            TEST_ASSERT_TRUE(all[i] == (float)value / 2147483648.0f);
        }
        check_seeks(all, frames, 0.0f);
        free(all);
    }
}

/* The tone must be where it was before encoding, not a delay later. */
static void check_tone(const float *all, size_t frames, unsigned rate) {
    const uint32_t channels = format_decoder_get_channels(decoder);
    double error = 0.0;
    for (size_t i = 500u; i < frames - 500u; ++i) {
        double e = (double)all[i * channels] - 16000.0 / 32768.0 * sin(2.0 * 3.14159265358979 * 1000.0 * (double)i / rate);
        error += e * e;
    }
    error = 10.0 * log10(error / (double)(frames - 1000u) / 0.119);
    printf("  error %.1f dB\n", error);
    TEST_ASSERT_TRUE(error < -22.0); /* what is left at 24 kbit/s */
}

static void test_aac(void) {
    static const M4aOptions options[] = {
        { .content = M4A_AAC },
        { .content = M4A_AAC, .edit_list = true, .quicktime = true },
        { .content = M4A_AAC, .edit_list = true, .version_1 = true },
    };
    for (size_t i = 0u; i < sizeof(options) / sizeof(options[0]); ++i) {
        write_m4a_file(FILE_NAME, &options[i]);
        size_t frames;
        float *all = read_file(&frames);
        TEST_ASSERT_EQUAL(AUDIO_FORMAT_AAC, format_decoder_get_format_type(decoder));
        TEST_ASSERT_EQUAL_UINT32(1u, format_decoder_get_channels(decoder));
        TEST_ASSERT_EQUAL_UINT32(44100u, format_decoder_get_sample_rate(decoder));
        TEST_ASSERT_EQUAL_UINT(2u * 8000u, frames);
        check_tone(all, frames, 44100u);
        check_seeks(all, frames, 0.0f);
        free(all);
    }
}

static void test_short_aac_starts_in_the_flush(void) {
    /* All three packets are consumed before the first music leaves the decoder. */
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC, .frames = 512u });
    size_t frames;
    float *all = read_file(&frames);
    TEST_ASSERT_EQUAL_UINT(1024u, frames); /* upsampled from 22.05 kHz */
    check_seeks(all, frames, 0.0f);
    /* Compare to the same packets in the full clip, away from the resampler's edge. */
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC });
    float *full = read_file(&frames);
    TEST_ASSERT_EQUAL_MEMORY(full, all, 900u * sizeof(float));
    free(full);
    free(all);
}

static void test_he_aac_without_gapless_metadata(void) {
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_HE_AAC, .omit_trim = true });
    size_t frames;
    float *all = read_file(&frames);
    /* The decoder delay is longer than a packet. Seeking into the tail
     * needs to drain both packets again. */
    TEST_ASSERT_EQUAL_UINT(2048u * (sizeof(he_aac_sizes) / sizeof(he_aac_sizes[0])), frames);
    check_seeks(all, frames, 0.001f);
    const size_t channels = format_decoder_get_channels(decoder);
    float tail[1024 * 2];
    format_decoder_seek(decoder, frames - 1024u);
    TEST_ASSERT_EQUAL_UINT(1024u, format_decoder_read(decoder, tail, 1024u));
    for (size_t i = 0; i < 1024u * channels; ++i) {
        TEST_ASSERT_FLOAT_WITHIN(0.001f, all[(frames - 1024u) * channels + i], tail[i]);
    }
    TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, tail, 1u));
    free(all);
}

static void test_he_aac(void) {
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_HE_AAC });
    size_t frames;
    float *all = read_file(&frames);
    TEST_ASSERT_EQUAL_UINT32(44100u, format_decoder_get_sample_rate(decoder));
    TEST_ASSERT_EQUAL_UINT(20000u, frames);
    check_tone(all, frames, 44100u);
    check_seeks(all, frames, 0.001f);
    free(all);
}

/* Mono with directions for making it stereo. They are not in every packet, so a
 * seek must not lose them. */
static void test_he_aac_v2_stays_stereo_after_a_seek(void) {
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_HE_AAC_V2 });
    size_t frames;
    float *all = read_file(&frames);
    TEST_ASSERT_EQUAL_UINT(60000u, frames);
    TEST_ASSERT_EQUAL_UINT32(2u, format_decoder_get_channels(decoder));
    for (size_t at = 4000u; at + 2048u <= 56000u; at += 1500u) {
        float after[2048 * 2];
        double left = 0.0, right = 0.0;
        format_decoder_seek(decoder, at);
        for (size_t got = 0u; got < 2048u;) {
            size_t more = format_decoder_read(decoder, after + 2u * got, 2048u - got);
            TEST_ASSERT_TRUE(more > 0u);
            got += more;
        }
        for (size_t i = 0u; i < 2048u; ++i) {
            left += (double)after[2u * i] * after[2u * i];
            right += (double)after[2u * i + 1u] * after[2u * i + 1u];
            TEST_ASSERT_FLOAT_WITHIN(0.002f, all[2u * (at + i)], after[2u * i]);
            TEST_ASSERT_FLOAT_WITHIN(0.002f, all[2u * (at + i) + 1u], after[2u * i + 1u]);
        }
        /* It was 12 dB, but Apple's decoder makes it 14 as well: the format has
         * few levels to choose from. */
        TEST_ASSERT_FLOAT_WITHIN(0.5f, 14.0f, (float)(10.0 * log10(left / right)));
    }
    free(all);
}

/* Two at once, as at a change of track. */
static void test_two_files_at_once(void) {
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC });
    FormatDecoder *second = format_decoder_create();
    float a[1000], b[1000];
    TEST_ASSERT_TRUE(format_decoder_open(decoder, FILE_NAME));
    TEST_ASSERT_EQUAL_UINT(1000u, format_decoder_read(decoder, a, 1000u));
    TEST_ASSERT_TRUE(format_decoder_open(second, FILE_NAME));
    TEST_ASSERT_EQUAL_UINT(1000u, format_decoder_read(second, b, 1000u));
    TEST_ASSERT_EQUAL_MEMORY(a, b, sizeof(a));
    TEST_ASSERT_EQUAL_UINT(1000u, format_decoder_read(decoder, a, 1000u));
    TEST_ASSERT_EQUAL_UINT(1000u, format_decoder_read(second, b, 1000u));
    TEST_ASSERT_EQUAL_MEMORY(a, b, sizeof(a));
    format_decoder_destroy(second);
}

/* A decoder must do without its memory when another file needs it, and then go on
 * as if nothing had happened. Any file that does not open sets that off. */
static void test_making_room(void) {
    FormatDecoder *second = format_decoder_create();
    for (int kind = 0; kind < 5; ++kind) {
        switch (kind) {
            case 0: write_flac_file(FILE_NAME, 96000u, 24u, 2u, 20000u, NULL, 0u); break;
            case 1: write_mp3_file(FILE_NAME, &(Mp3Options){ .frames = 40u, .padded = true, .slow = true }); break;
            case 2: write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_ALAC }); break;
            case 3: write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC }); break;
            default: write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_HE_AAC }); break;
        }
        size_t frames;
        float *all = read_file(&frames), some[2000];
        const uint32_t channels = format_decoder_get_channels(decoder);
        const uint32_t rate = format_decoder_get_sample_rate(decoder);
        const float error = kind == 4 ? 0.001f : 0.0f; /* HE-AAC remembers more than we go back */

        /* At the end, where the next track is opened */
        TEST_ASSERT_FALSE(format_decoder_open(second, "nuno_test_nothing"));
        TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, some, 1000u));
        TEST_ASSERT_EQUAL_UINT(frames, format_decoder_get_position(decoder));
        TEST_ASSERT_EQUAL_UINT64(frames, format_decoder_get_length(decoder));
        TEST_ASSERT_EQUAL_UINT32(rate, format_decoder_get_sample_rate(decoder));
        TEST_ASSERT_EQUAL_UINT32(channels, format_decoder_get_channels(decoder));

        /* Back into the track, and once more halfway */
        format_decoder_seek(decoder, frames / 3u);
        for (size_t at = frames / 3u, i = 0u; i < 4u; ++i, at += 1000u) {
            TEST_ASSERT_EQUAL_UINT(at, format_decoder_get_position(decoder));
            TEST_ASSERT_EQUAL_UINT(1000u, format_decoder_read(decoder, some, 1000u));
            for (size_t k = 0u; k < 1000u * channels; ++k) {
                TEST_ASSERT_TRUE(fabsf(some[k] - all[at * channels + k]) <= error);
            }
            TEST_ASSERT_FALSE(format_decoder_open(second, "nuno_test_nothing"));
        }

        /* The file is gone: that is the end of the track. */
        remove(FILE_NAME);
        TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, some, 1000u));
        TEST_ASSERT_EQUAL_UINT32(rate, format_decoder_get_sample_rate(decoder));
        TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, some, 1000u));
        format_decoder_seek(decoder, 0u);
        TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, some, 1000u));
        free(all);
    }
    format_decoder_destroy(second);
}

static void test_files_that_we_cannot_play(void) {
    static const char *const entries[] = { "drms", "enca", "ac-3", "Opus" };
    for (size_t i = 0u; i < sizeof(entries) / sizeof(entries[0]); ++i) {
        write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC, .sample_entry = entries[i] });
        TEST_ASSERT_FALSE(format_decoder_open(decoder, FILE_NAME));
        TEST_ASSERT_EQUAL(FD_ERROR_INVALID_FORMAT, format_decoder_get_last_error(decoder));
    }
}

/* A packet that lies about itself must not get past the checks. */
static void test_hostile_alac_packets(void) {
    static const struct { unsigned offset; uint8_t value; } changes[] = {
        { 2u, 0x10u | 0x02u }, /* partial: the next 32 bits are the number of frames */
        { 0u, 0x00u },         /* a mono element in a stereo file */
        { 2u, 0x0Eu },         /* a shift that does not exist */
        { 2u, 0x0Cu },         /* a shift by all 16 bits */
    };
    for (size_t i = 0u; i < sizeof(changes) / sizeof(changes[0]); ++i) {
        write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_ALAC, .moov_last = true });
        FILE *file = fopen(FILE_NAME, "r+b");
        TEST_ASSERT_NOT_NULL(file);
        fseek(file, 16 + 8 + (long)changes[i].offset, SEEK_SET); /* the first packet */
        fputc(changes[i].value, file);
        fclose(file);
        size_t frames;
        float *all = read_file(&frames);
        /* Silence instead, and the rest is where it was. */
        for (unsigned k = 0u; k < 2u * 4096u; ++k) {
            TEST_ASSERT_TRUE(all[k] == 0.0f);
        }
        for (unsigned k = 2u * 4096u; k < 2u * frames; ++k) {
            TEST_ASSERT_TRUE(all[k] == triangle(k / 2u, k % 2u));
        }
        free(all);
    }
}

static void test_file_that_is_cut_short(void) {
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_PLAIN, .rate = 44100u, .bits = 16u, .channels = 2u,
                                             .frames = 50000u, .packet_frames = 1000u });
    FILE *file = fopen(FILE_NAME, "rb");
    TEST_ASSERT_NOT_NULL(file);
    uint8_t *data = malloc(300000u);
    size_t size = fread(data, 1u, 300000u, file);
    fclose(file);
    Bytes half = {0};
    put(&half, data, size / 2u);
    free(data);
    save(FILE_NAME, &half);
    TEST_ASSERT_TRUE(format_decoder_open(decoder, FILE_NAME));
    float some[2000];
    size_t frames = 0u, got;
    while ((got = format_decoder_read(decoder, some, 1000u)) > 0u) {
        frames += got;
    }
    TEST_ASSERT_TRUE(frames > 20000u && frames < 26000u);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_ways_to_store_it);
    RUN_TEST(test_long_lossless_files);
    RUN_TEST(test_aac);
    RUN_TEST(test_short_aac_starts_in_the_flush);
    RUN_TEST(test_he_aac);
    RUN_TEST(test_he_aac_without_gapless_metadata);
    RUN_TEST(test_he_aac_v2_stays_stereo_after_a_seek);
    RUN_TEST(test_two_files_at_once);
    RUN_TEST(test_making_room);
    RUN_TEST(test_files_that_we_cannot_play);
    RUN_TEST(test_hostile_alac_packets);
    RUN_TEST(test_file_that_is_cut_short);
    return UNITY_END();
}
