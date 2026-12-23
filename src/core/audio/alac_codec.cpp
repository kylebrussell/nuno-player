/*
 * Apple Lossless, through Apple's own decoder.
 *
 * That decoder trusts what it reads: a packet can tell it to write any number of
 * samples, or to read far past its end. So the settings and the start of every
 * packet are checked here first, and what it can still read too much of stays
 * within our own memory.
 */
#include "core/audio/m4a_codec.h"

#include "ALACBitUtilities.h"
#include "ALACDecoder.h"

#include <new>
#include <stdlib.h>
#include <string.h>

namespace {

const uint32_t kMinFrames = 32u;    /* the predictor writes this many regardless */
const uint32_t kMaxFrames = 16384u; /* encoders use 4096 */

struct Alac {
    M4aCodec codec; /* first */
    uint32_t bit_depth;
    uint32_t sample_bytes;
    uint8_t *output;
    ALACDecoder decoder;
};

uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

struct BitReader {
    const uint8_t *data;
    uint32_t at, end;

    bool get(uint32_t bits, uint32_t *value) {
        if (bits > end - at) {
            return false;
        }
        *value = 0u;
        for (; bits > 0u; --bits, ++at) {
            *value = (*value << 1) | ((data[at / 8u] >> (7u - at % 8u)) & 1u);
        }
        return true;
    }
    bool skip(uint32_t bits) {
        if (bits > end - at) {
            return false;
        }
        at += bits;
        return true;
    }
};

/* Whether a packet is safe to decode, and how many frames it will give. */
bool check_packet(const Alac *alac, size_t size, uint32_t *frames) {
    const M4aCodec &codec = alac->codec;
    BitReader bits = { codec.input, 0u, (uint32_t)size * 8u };
    uint32_t tag, unused, partial, shift, escape;

    /* All channels must be in the first element: another one could not be
     * checked before decoding this one. Encoders always do it that way. */
    if (!bits.get(3u, &tag) || !bits.get(4u, &unused) || !bits.get(12u, &unused) ||
        !bits.get(1u, &partial) || !bits.get(2u, &shift) || !bits.get(1u, &escape) ||
        (codec.channels == 2u ? tag != ID_CPE : (tag != ID_SCE && tag != ID_LFE)) ||
        shift * 8u + 8u > alac->bit_depth || shift == 3u) {
        return false;
    }
    *frames = codec.packet_frames;
    if (partial && (!bits.get(32u, frames) || *frames == 0u || *frames > codec.packet_frames)) {
        return false;
    }
    if (escape) { /* not compressed */
        return bits.skip(*frames * codec.channels * alac->bit_depth);
    }
    /* The decoder shifts by the first of these, and by the second less one. */
    uint32_t mix_bits, scale_bits, coefficients;
    if (!bits.get(8u, &mix_bits) || mix_bits > 31u || !bits.skip(8u)) {
        return false;
    }
    for (uint32_t c = 0u; c < codec.channels; ++c) {
        if (!bits.skip(4u) || !bits.get(4u, &scale_bits) || scale_bits == 0u || !bits.skip(3u) ||
            !bits.get(5u, &coefficients) || !bits.skip(16u * coefficients)) {
            return false;
        }
    }
    return bits.skip(*frames * codec.channels * shift * 8u);
}

size_t decode(M4aCodec *codec, size_t size) {
    Alac *alac = reinterpret_cast<Alac *>(codec);
    uint32_t frames = 0u, got = 0u;
    if (size == 0u || !check_packet(alac, size, &frames)) {
        return 0u;
    }
    BitBuffer bits;
    BitBufferInit(&bits, codec->input, (uint32_t)size);
    int32_t status = alac->decoder.Decode(&bits, alac->output, codec->packet_frames, codec->channels, &got);
    return (status == ALAC_noErr && got <= codec->packet_frames) ? got : 0u;
}

void get(const M4aCodec *codec, size_t first, float *out, size_t frames) {
    const Alac *alac = reinterpret_cast<const Alac *>(codec);
    const float scale = 1.0f / 2147483648.0f;
    const uint8_t *in = alac->output + first * codec->channels * alac->sample_bytes;
    size_t samples = frames * codec->channels;
    if (alac->sample_bytes == 2u) {
        for (const int16_t *from = reinterpret_cast<const int16_t *>(in); samples > 0u; --samples) {
            *out++ = (float)*from++ * (1.0f / 32768.0f);
        }
    } else if (alac->sample_bytes == 3u) {
        for (; samples > 0u; --samples, in += 3) {
            *out++ = (float)(int32_t)(((uint32_t)in[2] << 24) | ((uint32_t)in[1] << 16) |
                                      ((uint32_t)in[0] << 8)) * scale;
        }
    } else {
        for (const int32_t *from = reinterpret_cast<const int32_t *>(in); samples > 0u; --samples) {
            *out++ = (float)*from++ * scale;
        }
    }
}

void reset(M4aCodec *) {} /* every packet stands on its own */

void close(M4aCodec *codec) {
    Alac *alac = reinterpret_cast<Alac *>(codec);
    alac->decoder.~ALACDecoder();
    free(codec->input);
    free(alac);
}

} /* namespace */

M4aCodec *AlacCodec_Open(const uint8_t *config) {
    const uint32_t frames = be32(config), bit_depth = config[5], channels = config[9];
    /* The limits on the last two keep numbers inside the decoder from running
     * over. Encoders use 40 and 14. */
    if (frames < kMinFrames || frames > kMaxFrames || config[4] != 0u || channels < 1u || channels > 2u ||
        (bit_depth != 16u && bit_depth != 20u && bit_depth != 24u && bit_depth != 32u) ||
        config[6] > 72u || config[8] < 1u || config[8] > 16u) {
        return nullptr;
    }

    /* Not `new`: that would bring in the whole machinery for exceptions. */
    void *memory = calloc(1u, sizeof(Alac));
    if (!memory) {
        return nullptr;
    }
    Alac *alac = new (memory) Alac;
    M4aCodec *codec = &alac->codec;
    alac->bit_depth = bit_depth;
    alac->sample_bytes = bit_depth == 16u ? 2u : bit_depth == 32u ? 4u : 3u;
    codec->rate = be32(config + 20);
    codec->channels = channels;
    codec->packet_frames = frames;
    codec->decode = decode;
    codec->get = get;
    codec->reset = reset;
    codec->close = close;

    /* A packet is never larger than the audio in it, but for its header. The
     * output comes right behind the input: that is where the decoder ends up if
     * it reads on after the end of a damaged packet, by up to the packet's size. */
    const size_t output = frames * channels * alac->sample_bytes;
    codec->input_room = (output + 64u + 7u) & ~(size_t)7u;
    codec->input = static_cast<uint8_t *>(calloc(1u, 2u * codec->input_room + 64u));
    uint8_t copy[24];
    memcpy(copy, config, sizeof(copy));
    if (!codec->input || alac->decoder.Init(copy, sizeof(copy)) != ALAC_noErr) {
        close(codec);
        return nullptr;
    }
    alac->output = codec->input + codec->input_room;
    return codec;
}
