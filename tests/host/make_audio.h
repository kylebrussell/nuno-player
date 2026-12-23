/* Small audio files for the tests, written from scratch. */
#ifndef MAKE_AUDIO_H
#define MAKE_AUDIO_H

#include "FLAC/metadata.h"
#include "FLAC/stream_encoder.h"
#include "unity.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *data;
    size_t size, room;
} Bytes;

static inline void put(Bytes *out, const void *data, size_t size) {
    if (out->size + size > out->room) {
        out->room = (out->size + size) * 2u;
        out->data = realloc(out->data, out->room);
    }
    memcpy(out->data + out->size, data, size);
    out->size += size;
}

static inline void put_be(Bytes *out, uint64_t value, unsigned bytes) {
    while (bytes-- > 0u) {
        uint8_t byte = (uint8_t)(value >> (8u * bytes));
        put(out, &byte, 1u);
    }
}

static inline void put_le(Bytes *out, uint64_t value, unsigned bytes) {
    for (unsigned i = 0u; i < bytes; ++i) {
        uint8_t byte = (uint8_t)(value >> (8u * i));
        put(out, &byte, 1u);
    }
}

static inline void put_text(Bytes *out, const char *text) { put(out, text, strlen(text)); }

static inline void save(const char *path, Bytes *out) {
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_UINT(out->size, fwrite(out->data, 1u, out->size, file));
    fclose(file);
    free(out->data);
    memset(out, 0, sizeof(*out));
}

/* A test signal: every sample of every channel is different, using all bits. */
static inline int32_t numbered(uint32_t frame, uint32_t channel) {
    return (int32_t)((frame * 2u + channel + 1u) * 0x9E3779B1u);
}

/* --- MP3 ---------------------------------------------------------------- */

typedef struct {
    bool slow;        /* 22.05 kHz instead of 44.1 kHz */
    bool padded;      /* reach the bit rate exactly */
    bool borrow;      /* keep each frame's data in the one before */
    bool varying;     /* bit rate */
    unsigned frames;
    const char *notes; /* "Info", "Xing" or "VBRI" */
    unsigned delay, padding;
} Mp3Options;

typedef struct {
    uint8_t *at;
    unsigned bit;
} BitWriter;

static inline void put_bits(BitWriter *out, uint32_t value, unsigned count) {
    while (count-- > 0u) {
        if ((value >> count) & 1u) {
            out->at[out->bit / 8u] |= (uint8_t)(0x80u >> (out->bit % 8u));
        }
        out->bit++;
    }
}

/* A frame whose sound depends on `number`: one line of the spectrum. */
static inline void mp3_audio(uint8_t *frame, uint8_t *data, unsigned number, const Mp3Options *o) {
    BitWriter side = { frame + 4, 0u }, main_data = { data, 0u };
    put_bits(&side, (o->borrow && number > 0u) ? 16u : 0u, o->slow ? 8u : 9u);
    put_bits(&side, 0u, o->slow ? 1u : 9u);
    for (unsigned granule = 0u; granule < (o->slow ? 1u : 2u); ++granule) {
        uint32_t mix = (2u * number + granule) * 0x9E3779B1u;
        unsigned line = 2u + ((mix ^ (mix >> 15)) * 0x85EBCA6Bu >> 8) % 29u;
        put_bits(&side, line + 3u, 12u);  /* length */
        put_bits(&side, line + 1u, 9u);   /* pairs */
        put_bits(&side, 196u, 8u);        /* gain */
        put_bits(&side, 0u, o->slow ? 9u : 4u);
        put_bits(&side, 0u, 1u);
        put_bits(&side, (1u << 10) | (1u << 5) | 1u, 15u); /* Huffman table 1 */
        put_bits(&side, 0u, o->slow ? 9u : 10u);
        put_bits(&main_data, 0xFFFFFFFFu, line);
        put_bits(&main_data, 2u, 3u);
    }
}

static inline void write_mp3_file(const char *path, const Mp3Options *o) {
    const unsigned rate = o->slow ? 22050u : 44100u;
    const unsigned side_end = 4u + (o->slow ? 9u : 17u), samples_per_byte = o->slow ? 72u : 144u;
    const unsigned slow_rates[] = { 64, 80, 96 }, rates[] = { 128, 160, 192 };
    unsigned *starts = calloc(o->frames + 1u, sizeof(unsigned));
    Bytes audio = {0}, out = {0};
    unsigned rest = 0u;

    for (unsigned n = 0u; n < o->frames; ++n) {
        unsigned index = o->varying ? (n * n / 7u) % 3u : 0u;
        unsigned kbps = o->slow ? slow_rates[index] : rates[index];
        unsigned bytes = samples_per_byte * 1000u * kbps / rate, pad = 0u;
        rest += samples_per_byte * 1000u * kbps % rate;
        if (o->padded && rest >= rate) {
            rest -= rate;
            pad = 1u;
        }
        uint8_t frame[1100] = { 0xFF, o->slow ? 0xF3 : 0xFB,
                                (uint8_t)(((o->slow ? 8u : 9u) + index) << 4 | pad << 1), 0xC0 };
        uint8_t data[16] = {0};
        mp3_audio(frame, data, n, o);
        starts[n] = (unsigned)audio.size;
        if (o->borrow && n > 0u) {
            memcpy(audio.data + audio.size - 16u, data, 16u);
        } else {
            memcpy(frame + side_end, data, 16u);
        }
        put(&audio, frame, bytes + pad);
    }
    starts[o->frames] = (unsigned)audio.size;

    if (o->notes) {
        uint8_t frame[1100] = { 0xFF, o->slow ? 0xF3 : 0xFB, 0xE0, 0xC0 };
        const unsigned bytes = samples_per_byte * 1000u * (o->slow ? 160u : 320u) / rate;
        const unsigned all = bytes + (unsigned)audio.size;
        Bytes notes = {0};
        put_text(&notes, o->notes);
        if (o->notes[0] == 'V') {
            put_be(&notes, 1u, 2u); put_be(&notes, 0u, 2u); put_be(&notes, 75u, 2u);
            put_be(&notes, all, 4u); put_be(&notes, o->frames, 4u);
            put_be(&notes, o->frames / 5u, 2u); put_be(&notes, 1u, 2u);
            put_be(&notes, 2u, 2u); put_be(&notes, 5u, 2u);
            for (unsigned i = 0u; i < o->frames / 5u; ++i) {
                put_be(&notes, starts[5u * i + 5u] - starts[5u * i] + (i == 0u ? bytes : 0u), 2u);
            }
            memcpy(frame + 36, notes.data, notes.size);
        } else {
            put_be(&notes, 7u, 4u); put_be(&notes, o->frames, 4u); put_be(&notes, all, 4u);
            for (unsigned i = 0u; i < 100u; ++i) {
                put_be(&notes, (starts[i * o->frames / 100u] + bytes) * 256ull / all, 1u);
            }
            put_text(&notes, "LAME3.100");
            put(&notes, (uint8_t[12]){0}, 12u);
            put_be(&notes, o->delay << 12 | o->padding, 3u);
            memcpy(frame + side_end, notes.data, notes.size);
        }
        free(notes.data);
        put(&out, frame, bytes);
    }
    put(&out, audio.data, audio.size);
    free(audio.data);
    free(starts);
    save(path, &out);
}

/* --- FLAC --------------------------------------------------------------- */

static inline void write_flac_file(const char *path, uint32_t rate, unsigned bits, unsigned channels,
                                   unsigned frames, FLAC__StreamMetadata **metadata, unsigned blocks) {
    FLAC__StreamEncoder *encoder = FLAC__stream_encoder_new();
    FLAC__stream_encoder_set_channels(encoder, channels);
    FLAC__stream_encoder_set_bits_per_sample(encoder, bits);
    FLAC__stream_encoder_set_sample_rate(encoder, rate);
    FLAC__stream_encoder_set_streamable_subset(encoder, false);
    /* With more, libFLAC adds to a null pointer, which UBSan objects to. */
    FLAC__stream_encoder_set_max_residual_partition_order(encoder, 0u);
    if (blocks > 0u) {
        FLAC__stream_encoder_set_metadata(encoder, metadata, blocks);
    }
    TEST_ASSERT_EQUAL(FLAC__STREAM_ENCODER_INIT_STATUS_OK,
                      FLAC__stream_encoder_init_file(encoder, path, NULL, NULL));
    for (unsigned i = 0u; i < frames; ++i) {
        FLAC__int32 frame[8];
        for (unsigned c = 0u; c < channels; ++c) {
            /* Part noise, part something that compresses. */
            int32_t value = numbered(i, c) >> ((i / 1000u) % 3u * 9u);
            frame[c] = value >> (32u - bits);
        }
        TEST_ASSERT_TRUE(FLAC__stream_encoder_process_interleaved(encoder, frame, 1u));
    }
    TEST_ASSERT_TRUE(FLAC__stream_encoder_finish(encoder));
    FLAC__stream_encoder_delete(encoder);
}

#endif /* MAKE_AUDIO_H */
