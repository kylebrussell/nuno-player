/* What each format decodes to, sample for sample. */
#include "make_audio.h"
#include "nuno/format_decoder.h"

#include <math.h>

#define FILE_NAME "nuno_test_decoders.tmp"
#define FULL      2147483648.0

static FormatDecoder *decoder;
void setUp(void) { decoder = format_decoder_create(); }
void tearDown(void) {
    format_decoder_destroy(decoder);
    remove(FILE_NAME);
}

static void open_file(void) {
    if (!format_decoder_open(decoder, FILE_NAME)) {
        TEST_FAIL_MESSAGE("does not open");
    }
}

/* Read to the end, in uneven pieces. */
static float *read_all(size_t *frames) {
    const uint32_t channels = format_decoder_get_channels(decoder);
    size_t room = 4096u, got;
    float *all = malloc(room * channels * sizeof(float));
    *frames = 0u;
    while ((got = format_decoder_read(decoder, all + *frames * channels, 1u + *frames % 777u)) > 0u) {
        *frames += got;
        if (*frames + 1000u > room) {
            room *= 2u;
            all = realloc(all, room * channels * sizeof(float));
        }
    }
    return all;
}

/* Reading after a seek must give what reading straight through gave. */
static void check_seeks(const float *all, size_t frames) {
    const uint32_t channels = format_decoder_get_channels(decoder);
    float after[600 * 2];
    const size_t places[] = { frames / 2u, 1u, frames - 1u, frames / 3u, 0u, frames * 9u / 10u };
    for (size_t i = 0u; i < sizeof(places) / sizeof(places[0]); ++i) {
        size_t wanted = frames - places[i] < 600u ? frames - places[i] : 600u;
        format_decoder_seek(decoder, places[i]);
        TEST_ASSERT_EQUAL(FD_ERROR_NONE, format_decoder_get_last_error(decoder));
        TEST_ASSERT_EQUAL_UINT(places[i], format_decoder_get_position(decoder));
        TEST_ASSERT_EQUAL_UINT(wanted, format_decoder_read(decoder, after, wanted));
        TEST_ASSERT_EQUAL_UINT(places[i] + wanted, format_decoder_get_position(decoder));
        TEST_ASSERT_EQUAL_MEMORY(all + places[i] * channels, after, wanted * channels * sizeof(float));
    }
    format_decoder_seek(decoder, frames);
    TEST_ASSERT_EQUAL_UINT(0u, format_decoder_read(decoder, after, 600u));
    TEST_ASSERT_EQUAL_UINT(frames, format_decoder_get_position(decoder));
}

/* --- WAV and AIFF ------------------------------------------------------- */

#define PCM_FRAMES 5000u

typedef struct {
    const char *type; /* AIFC compression type; "" for AIFF, NULL for WAV */
    unsigned bits, bytes;
    bool big, is_float, extensible;
} PcmKind;

static void write_sample(Bytes *out, int32_t value, const PcmKind *kind) {
    uint32_t bits = (uint32_t)value;
    if (kind->is_float) {
        float x = (float)value / (float)FULL;
        memcpy(&bits, &x, sizeof(bits));
    } else {
        bits &= 0xFFFFFFFFu << (32u - kind->bits);
        bits ^= (!kind->type && kind->bytes == 1u) ? 0x80000000u : 0u;
    }
    bits >>= 32u - 8u * kind->bytes;
    kind->big ? put_be(out, bits, kind->bytes) : put_le(out, bits, kind->bytes);
}

static void write_pcm(const PcmKind *kind, unsigned rate, unsigned frames) {
    const unsigned size = frames * 2u * kind->bytes;
    Bytes out = {0};
    if (kind->type) {
        bool compressed = kind->type[0] != '\0';
        put_text(&out, "FORM"); put_be(&out, size + 100u, 4u);
        put_text(&out, compressed ? "AIFCNAME" : "AIFFNAME"); put_be(&out, 3u, 4u);
        put(&out, "abc", 4u); /* an odd size, then a byte to make it even */
        put_text(&out, "COMM"); put_be(&out, compressed ? 24u : 18u, 4u);
        put_be(&out, 2u, 2u); put_be(&out, frames, 4u); put_be(&out, kind->bits, 2u);
        unsigned exponent = 31u;
        uint32_t mantissa = rate;
        for (; !(mantissa >> 31); mantissa <<= 1) {
            exponent--;
        }
        put_be(&out, 16383u + exponent, 2u); put_be(&out, mantissa, 4u); put_be(&out, 0u, 4u);
        if (compressed) {
            put_text(&out, kind->type); put_be(&out, 0u, 2u);
        }
        put_text(&out, "SSND"); put_be(&out, size + 8u, 4u); put_be(&out, 0u, 8u);
    } else {
        put_text(&out, "RIFF"); put_le(&out, size + 100u, 4u);
        put_text(&out, "WAVEjunk"); put_le(&out, 3u, 4u); put(&out, "abc", 4u);
        put_text(&out, "fmt "); put_le(&out, kind->extensible ? 40u : 16u, 4u);
        put_le(&out, kind->extensible ? 0xFFFEu : kind->is_float ? 3u : 1u, 2u);
        put_le(&out, 2u, 2u); put_le(&out, rate, 4u); put_le(&out, rate * 2u * kind->bytes, 4u);
        put_le(&out, 2u * kind->bytes, 2u); put_le(&out, 8u * kind->bytes, 2u);
        if (kind->extensible) {
            put_le(&out, 22u, 2u); put_le(&out, kind->bits, 2u); put_le(&out, 3u, 4u);
            put_le(&out, kind->is_float ? 3u : 1u, 2u);
            put(&out, "\0\0\0\0\x10\0\x80\0\0\xaa\0\x38\x9b\x71", 14u);
        }
        put_text(&out, "data"); put_le(&out, size, 4u);
    }
    for (unsigned i = 0u; i < frames; ++i) {
        write_sample(&out, numbered(i, 0u), kind);
        write_sample(&out, numbered(i, 1u), kind);
    }
    put_text(&out, "LIST\4"); /* something after the audio */
    save(FILE_NAME, &out);
}

static float expected(int32_t value, unsigned bits) {
    return (float)(value & (int32_t)(0xFFFFFFFFu << (32u - bits))) / (float)FULL;
}

static void test_uncompressed(void) {
    static const PcmKind kinds[] = {
        { NULL, 8, 1, false, false, false },  { NULL, 16, 2, false, false, false },
        { NULL, 24, 3, false, false, false }, { NULL, 32, 4, false, false, false },
        { NULL, 32, 4, false, true, false },  { NULL, 24, 3, false, false, true },
        { NULL, 20, 3, false, false, true },  { NULL, 24, 4, false, false, true },
        { NULL, 32, 4, false, true, true },   { "", 8, 1, true, false, false },
        { "", 16, 2, true, false, false },    { "", 24, 3, true, false, false },
        { "", 32, 4, true, false, false },    { "NONE", 16, 2, true, false, false },
        { "sowt", 16, 2, false, false, false }, { "in24", 24, 3, true, false, false },
        { "in32", 32, 4, true, false, false }, { "fl32", 32, 4, true, true, false },
    };
    for (size_t k = 0u; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        write_pcm(&kinds[k], 96000u, PCM_FRAMES);
        open_file();
        TEST_ASSERT_EQUAL(kinds[k].type ? AUDIO_FORMAT_AIFF : AUDIO_FORMAT_WAV,
                          format_decoder_get_format_type(decoder));
        TEST_ASSERT_EQUAL_UINT32(96000u, format_decoder_get_sample_rate(decoder));
        TEST_ASSERT_EQUAL_UINT64(PCM_FRAMES, format_decoder_get_length(decoder));
        size_t frames;
        float *all = read_all(&frames);
        TEST_ASSERT_EQUAL_UINT(PCM_FRAMES, frames);
        for (unsigned i = 0u; i < 2u * PCM_FRAMES; ++i) {
            float want = expected(numbered(i / 2u, i % 2u), kinds[k].bits);
            if (all[i] != want) {
                printf("kind %zu, sample %u: %.9g, not %.9g\n", k, i, (double)all[i], (double)want);
                TEST_FAIL();
            }
        }
        check_seeks(all, frames);
        free(all);
    }
}

static void test_wav_of_uncertain_size(void) {
    static const PcmKind kind = { NULL, 16, 2, false, false, false };
    static const uint32_t sizes[] = { 0u, 0xFFFFFFFFu, 1000000u };
    for (size_t i = 0u; i < 3u; ++i) {
        write_pcm(&kind, 44100u, 1000u);
        FILE *file = fopen(FILE_NAME, "r+b");
        TEST_ASSERT_NOT_NULL(file);
        const uint8_t size[4] = { (uint8_t)sizes[i], (uint8_t)(sizes[i] >> 8),
                                  (uint8_t)(sizes[i] >> 16), (uint8_t)(sizes[i] >> 24) };
        fseek(file, 12 + 12 + 24 + 4, SEEK_SET);
        fwrite(size, 1u, 4u, file);
        fclose(file);
        open_file();
        /* Whatever is there gets played: here with the 5 bytes after it. */
        TEST_ASSERT_EQUAL_UINT64(1001u, format_decoder_get_length(decoder));
        size_t frames;
        free(read_all(&frames));
        TEST_ASSERT_EQUAL_UINT(1001u, frames);
    }
}

static void test_float_file_with_nonsense(void) {
    static const PcmKind kind = { NULL, 32, 4, false, true, false };
    write_pcm(&kind, 44100u, 4u);
    static const uint32_t odd[] = { 0x7FC00000u, 0xFF800000u, 0x7F800000u, 0x7149F2CAu, 0xFFFFFFFFu };
    FILE *file = fopen(FILE_NAME, "r+b");
    TEST_ASSERT_NOT_NULL(file);
    fseek(file, 12 + 12 + 24 + 8, SEEK_SET);
    fwrite(odd, 4u, 5u, file);
    fclose(file);
    open_file();
    float all[8];
    TEST_ASSERT_EQUAL_UINT(4u, format_decoder_read(decoder, all, 4u));
    TEST_ASSERT_TRUE(all[0] == 0.0f && all[1] == -128.0f && all[2] == 128.0f && all[3] == 128.0f);
    TEST_ASSERT_TRUE(all[4] == 0.0f);
}

/* --- FLAC --------------------------------------------------------------- */

static void test_flac(void) {
    static const struct { uint32_t rate; unsigned bits, channels; } kinds[] = {
        { 32000, 8, 2 }, { 44100, 16, 1 }, { 44100, 16, 2 }, { 48000, 24, 2 }, { 88200, 20, 2 },
        { 96000, 24, 2 }, { 176400, 24, 2 }, { 192000, 24, 2 }, { 192000, 32, 2 }, { 22050, 16, 2 },
    };
    for (size_t k = 0u; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        const unsigned channels = kinds[k].channels, factor = kinds[k].rate < 32000u ? 2u : 1u;
        write_flac_file(FILE_NAME, kinds[k].rate, kinds[k].bits, channels, 20000u, NULL, 0u);
        open_file();
        TEST_ASSERT_EQUAL_UINT32(kinds[k].rate * factor, format_decoder_get_sample_rate(decoder));
        TEST_ASSERT_EQUAL_UINT64(20000u * factor, format_decoder_get_length(decoder));
        size_t frames;
        float *all = read_all(&frames);
        TEST_ASSERT_EQUAL_UINT(20000u * factor, frames);
        for (unsigned i = 0u; i < 20000u * channels; ++i) {
            int32_t value = numbered(i / channels, i % channels) >> ((i / channels / 1000u) % 3u * 9u);
            /* The upsampler leaves the original samples as they are. */
            float got = all[(size_t)(i / channels) * factor * channels + i % channels];
            TEST_ASSERT_TRUE(got == expected(value, kinds[k].bits));
        }
        check_seeks(all, frames);
        free(all);
    }
}

/* Metadata of any size is skipped, not read. */
static void test_flac_with_a_large_picture_and_a_seek_table(void) {
    FLAC__StreamMetadata *blocks[2] = { FLAC__metadata_object_new(FLAC__METADATA_TYPE_APPLICATION),
                                        FLAC__metadata_object_new(FLAC__METADATA_TYPE_SEEKTABLE) };
    FLAC__byte *filler = calloc(1u, 900000u);
    FLAC__metadata_object_application_set_data(blocks[0], filler, 900000u, false);
    FLAC__metadata_object_seektable_template_append_spaced_points(blocks[1], 50u, 60000u);
    write_flac_file(FILE_NAME, 48000u, 16u, 2u, 60000u, blocks, 2u);
    FLAC__metadata_object_delete(blocks[0]);
    FLAC__metadata_object_delete(blocks[1]);
    open_file();
    size_t frames;
    float *all = read_all(&frames);
    TEST_ASSERT_EQUAL_UINT(60000u, frames);
    check_seeks(all, frames);
    free(all);
}

/* A scratch in the middle costs that part, not the length or what follows. */
static void test_damaged_flac(void) {
    write_flac_file(FILE_NAME, 44100u, 16u, 2u, 60000u, NULL, 0u);
    open_file();
    size_t frames;
    float *whole = read_all(&frames);
    format_decoder_close(decoder);
    FILE *file = fopen(FILE_NAME, "r+b");
    TEST_ASSERT_NOT_NULL(file);
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, size / 2, SEEK_SET);
    for (int i = 0; i < 5000; ++i) {
        fputc(0x55, file);
    }
    fclose(file);

    open_file();
    size_t damaged_frames;
    float *damaged = read_all(&damaged_frames);
    TEST_ASSERT_EQUAL_UINT(frames, damaged_frames);
    TEST_ASSERT_EQUAL_MEMORY(whole, damaged, 20000u * 2u * sizeof(float));
    TEST_ASSERT_EQUAL_MEMORY(whole + 50000u * 2u, damaged + 50000u * 2u, 10000u * 2u * sizeof(float));
    free(whole);
    free(damaged);
}

static void test_rate_the_dac_cannot_reach(void) {
    write_flac_file(FILE_NAME, 37800u, 16u, 2u, 1000u, NULL, 0u);
    TEST_ASSERT_FALSE(format_decoder_open(decoder, FILE_NAME));
    TEST_ASSERT_EQUAL(FD_ERROR_INVALID_FORMAT, format_decoder_get_last_error(decoder));
    write_flac_file(FILE_NAME, 384000u, 16u, 2u, 1000u, NULL, 0u);
    TEST_ASSERT_FALSE(format_decoder_open(decoder, FILE_NAME));
}

/* --- MP3 ---------------------------------------------------------------- */

static float *decode_mp3(const Mp3Options *options, size_t *frames) {
    write_mp3_file(FILE_NAME, options);
    open_file();
    TEST_ASSERT_EQUAL(AUDIO_FORMAT_MP3, format_decoder_get_format_type(decoder));
    return read_all(frames);
}

static void test_mp3_is_gapless(void) {
    size_t raw_frames, frames;
    float *raw = decode_mp3(&(Mp3Options){ .frames = 200u, .padded = true }, &raw_frames);
    TEST_ASSERT_EQUAL_UINT(200u * 1152u, raw_frames);
    float peak = 0.0f;
    for (size_t i = 0u; i < raw_frames; ++i) {
        peak = fabsf(raw[i]) > peak ? fabsf(raw[i]) : peak;
    }
    TEST_ASSERT_TRUE(peak > 0.01f && peak < 1.0f);

    /* The padding ends inside the last frame; then before it; then so little of
     * it that the end of the music is still inside the decoder. */
    static const unsigned paddings[] = { 1000u, 2000u, 100u };
    for (size_t i = 0u; i < 3u; ++i) {
        float *music = decode_mp3(&(Mp3Options){ .frames = 200u, .padded = true, .notes = "Info",
                                                 .delay = 576u, .padding = paddings[i] }, &frames);
        TEST_ASSERT_EQUAL_UINT(200u * 1152u - 576u - paddings[i], frames);
        TEST_ASSERT_EQUAL_UINT64(frames, format_decoder_get_length(decoder));
        size_t same = raw_frames - 576u - 529u;
        same = same < frames ? same : frames;
        TEST_ASSERT_EQUAL_MEMORY(raw + 576u + 529u, music, same * sizeof(float));
        check_seeks(music, frames);
        free(music);
    }
    free(raw);
}

static void test_mp3_seeks_are_exact(void) {
    static const Mp3Options options[] = {
        { .frames = 300u },
        { .frames = 300u, .padded = true },
        { .frames = 300u, .padded = true, .borrow = true },
        { .frames = 300u, .padded = true, .borrow = true, .notes = "Info", .delay = 1105u, .padding = 900u },
        { .frames = 300u, .padded = true, .borrow = true, .varying = true, .notes = "VBRI" },
        { .frames = 300u, .padded = true, .borrow = true, .slow = true },
    };
    for (size_t i = 0u; i < sizeof(options) / sizeof(options[0]); ++i) {
        size_t frames;
        float *all = decode_mp3(&options[i], &frames);
        TEST_ASSERT_EQUAL_UINT64(frames, format_decoder_get_length(decoder));
        check_seeks(all, frames);
        free(all);
    }
}

/* Xing's table has steps of 1/256 of the file. */
static void test_mp3_seek_by_table(void) {
    size_t frames;
    float *all = decode_mp3(&(Mp3Options){ .frames = 3000u, .padded = true, .varying = true,
                                           .notes = "Xing", .delay = 576u, .padding = 1000u }, &frames);
    for (size_t place = 100000u; place < frames; place += 777777u) {
        float after[2000];
        format_decoder_seek(decoder, place);
        TEST_ASSERT_EQUAL_UINT(2000u, format_decoder_read(decoder, after, 2000u));
        size_t from = place > 40000u ? place - 40000u : 0u, found = 0u;
        for (size_t i = from; i < place + 40000u && i + 2000u < frames; ++i) {
            if (memcmp(all + i, after, sizeof(after)) == 0) {
                found = i;
                break;
            }
        }
        TEST_ASSERT_TRUE_MESSAGE(found > 0u, "not within a second of the place");
        /* From here to the end of the music, not of the file. */
        size_t left = 2000u, got;
        while ((got = format_decoder_read(decoder, after, 1000u)) > 0u) {
            left += got;
        }
        TEST_ASSERT_EQUAL_UINT(frames - found, left);
        TEST_ASSERT_EQUAL_UINT(FD_ERROR_NONE, format_decoder_get_last_error(decoder));
        TEST_ASSERT_TRUE(format_decoder_get_position(decoder) <= frames);
    }
    free(all);
}

static void test_mp3_with_something_else_in_it(void) {
    size_t frames;
    write_mp3_file(FILE_NAME, &(Mp3Options){ .frames = 100u });
    FILE *file = fopen(FILE_NAME, "r+b");
    TEST_ASSERT_NOT_NULL(file);
    fseek(file, 417 * 50, SEEK_SET);
    for (int i = 0; i < 1000; ++i) {
        fputc(0x33, file);
    }
    fclose(file);
    open_file();
    free(read_all(&frames));
    TEST_ASSERT_EQUAL_UINT(97u * 1152u, frames);
}

/* --- Slow files --------------------------------------------------------- */

static void test_slow_files_are_upsampled(void) {
    static const struct { unsigned rate, factor; } rates[] = {
        { 8000, 4 }, { 11025, 4 }, { 12000, 4 }, { 16000, 2 }, { 22050, 2 }, { 24000, 2 }
    };
    for (size_t r = 0u; r < sizeof(rates) / sizeof(rates[0]); ++r) {
        const unsigned rate = rates[r].rate, factor = rates[r].factor;
        Bytes out = {0};
        put_text(&out, "RIFF"); put_le(&out, 0u, 4u); put_text(&out, "WAVEfmt ");
        put_le(&out, 16u, 4u); put_le(&out, 3u, 2u); put_le(&out, 1u, 2u); put_le(&out, rate, 4u);
        put_le(&out, rate * 4u, 4u); put_le(&out, 4u, 2u); put_le(&out, 32u, 2u);
        put_text(&out, "data"); put_le(&out, 16000u, 4u);
        const double step = 2.0 * 3.14159265358979 * 0.4; /* 80% of what the file can hold */
        for (unsigned i = 0u; i < 4000u; ++i) {
            float x = (float)(0.5 * sin(step * i));
            put(&out, &x, 4u);
        }
        save(FILE_NAME, &out);
        open_file();
        TEST_ASSERT_EQUAL_UINT32(rate * factor, format_decoder_get_sample_rate(decoder));
        TEST_ASSERT_EQUAL_UINT64(4000u * factor, format_decoder_get_length(decoder));
        size_t frames;
        float *all = read_all(&frames);
        TEST_ASSERT_EQUAL_UINT(4000u * factor, frames);
        double error = 0.0;
        for (unsigned i = 100u * factor; i < 3900u * factor; ++i) {
            double e = (double)all[i] - 0.5 * sin(step * i / factor);
            error += e * e;
        }
        error = 10.0 * log10(error / (3800.0 * factor) / 0.125);
        printf("  %5u Hz x %u: images %.1f dB\n", rate, factor, error);
        TEST_ASSERT_TRUE(error < -60.0);
        check_seeks(all, frames);
        free(all);
    }
}

/* --- Gain --------------------------------------------------------------- */

static void test_gain(void) {
    write_flac_file(FILE_NAME, 44100u, 16u, 2u, 1000u, NULL, 0u);
    open_file();
    float plain[200], louder[200];
    TEST_ASSERT_EQUAL_UINT(100u, format_decoder_read(decoder, plain, 100u));
    format_decoder_set_gain(decoder, 1.75f);
    format_decoder_set_gain(decoder, NAN); /* ignored */
    format_decoder_set_gain(decoder, -1.0f);
    format_decoder_seek(decoder, 0u);
    TEST_ASSERT_EQUAL_UINT(100u, format_decoder_read(decoder, louder, 100u));
    for (unsigned i = 0u; i < 200u; ++i) {
        TEST_ASSERT_TRUE(louder[i] == plain[i] * 1.75f);
    }
    format_decoder_set_gain(decoder, 1.0f);
    format_decoder_seek(decoder, 0u);
    TEST_ASSERT_EQUAL_UINT(100u, format_decoder_read(decoder, louder, 100u));
    TEST_ASSERT_EQUAL_MEMORY(plain, louder, sizeof(plain));
    format_decoder_close(decoder);
    TEST_ASSERT_EQUAL_UINT64(0u, format_decoder_get_length(decoder));
    TEST_ASSERT_EQUAL_UINT64(0u, format_decoder_get_length(NULL));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_uncompressed);
    RUN_TEST(test_wav_of_uncertain_size);
    RUN_TEST(test_float_file_with_nonsense);
    RUN_TEST(test_flac);
    RUN_TEST(test_flac_with_a_large_picture_and_a_seek_table);
    RUN_TEST(test_damaged_flac);
    RUN_TEST(test_rate_the_dac_cannot_reach);
    RUN_TEST(test_mp3_is_gapless);
    RUN_TEST(test_mp3_seeks_are_exact);
    RUN_TEST(test_mp3_seek_by_table);
    RUN_TEST(test_mp3_with_something_else_in_it);
    RUN_TEST(test_slow_files_are_upsampled);
    RUN_TEST(test_gain);
    return UNITY_END();
}
