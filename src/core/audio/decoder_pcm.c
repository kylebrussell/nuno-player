/* Uncompressed audio: WAV and AIFF. */
#include "core/audio/decoder_private.h"
#include "core/audio/pcm_file.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    PcmFile file;
    uint64_t at; /* frame */
} PcmState;

static bool pcm_seek(FormatDecoder *decoder, uint64_t frame) {
    PcmState *s = decoder->state;
    s->at = frame;
    return fseek(decoder->file,
                 s->file.data + (long)(frame * s->file.channels * s->file.sample_bytes),
                 SEEK_SET) == 0;
}

static bool pcm_open(FormatDecoder *decoder) {
    PcmState *s = decoder->state = calloc(1u, sizeof(*s));
    if (!s) {
        return decoder_fail(decoder, FD_ERROR_MEMORY);
    }
    if (!PcmFile_Read(decoder->file, decoder->audio_start, decoder->file_size, &s->file)) {
        return false;
    }
    decoder->channels = s->file.channels;
    decoder->source_rate = s->file.rate;
    decoder->source_length = s->file.frames;
    return s->file.frames > 0u && pcm_seek(decoder, 0u);
}

/* Files can hold anything, and an infinity would stay in the equaliser. */
static float sane(uint32_t bits) {
    float value;
    if ((bits & 0x7FFFFFFFu) > 0x43000000u) { /* beyond 128, or not a number */
        return (bits & 0x7FFFFFFFu) > 0x7F800000u ? 0.0f : (bits >> 31) ? -128.0f : 128.0f;
    }
    memcpy(&value, &bits, sizeof(value));
    return value;
}

/* `in` and `out` may overlap, if `in` ends where `out` does. */
static void convert(const uint8_t *in, float *out, size_t samples, const PcmFile *file) {
    const float scale = 1.0f / 2147483648.0f;
    const bool big = (file->format & PCM_BIG) != 0u;
    switch (file->sample_bytes) {
        case 1: {
            const uint32_t flip = (file->format & PCM_UNSIGNED) ? 0x80u : 0u;
            for (; samples > 0u; --samples, ++in) {
                *out++ = (float)(int32_t)((in[0] ^ flip) << 24) * scale;
            }
            break;
        }
        case 2:
            for (const unsigned low = big, high = !big; samples > 0u; --samples, in += 2) {
                *out++ = (float)(int32_t)(((uint32_t)in[high] << 24) | ((uint32_t)in[low] << 16)) * scale;
            }
            break;
        case 3:
            for (const unsigned low = big ? 2u : 0u, high = big ? 0u : 2u; samples > 0u; --samples, in += 3) {
                *out++ = (float)(int32_t)(((uint32_t)in[high] << 24) | ((uint32_t)in[1] << 16) |
                                          ((uint32_t)in[low] << 8)) * scale;
            }
            break;
        default:
            for (; samples > 0u; --samples, in += 4) {
                uint32_t bits = big
                    ? ((uint32_t)in[0] << 24) | ((uint32_t)in[1] << 16) | ((uint32_t)in[2] << 8) | in[3]
                    : ((uint32_t)in[3] << 24) | ((uint32_t)in[2] << 16) | ((uint32_t)in[1] << 8) | in[0];
                *out++ = (file->format & PCM_FLOAT) ? sane(bits) : (float)(int32_t)bits * scale;
            }
            break;
    }
}

static size_t pcm_read(FormatDecoder *decoder, float *out, size_t frames) {
    PcmState *s = decoder->state;
    const PcmFile *file = &s->file;
    if (frames > file->frames - s->at) {
        frames = (size_t)(file->frames - s->at);
    }
    /* Read into the end of the output and convert from there: a sample is never
     * larger in the file than in memory. */
    const size_t frame_bytes = file->channels * file->sample_bytes;
    uint8_t *raw = (uint8_t *)out + frames * file->channels * (sizeof(float) - file->sample_bytes);
    size_t got = frames > 0u ? fread(raw, frame_bytes, frames, decoder->file) : 0u;
    convert(raw, out, got * file->channels, file);
    s->at += got;
    return got;
}

static void pcm_close(FormatDecoder *decoder) {
    free(decoder->state);
}

const DecoderBackend PcmBackend = {
    .open = pcm_open,
    .read = pcm_read,
    .seek = pcm_seek,
    .close = pcm_close,
};
