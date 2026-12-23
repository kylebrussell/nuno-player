/* AAC, through Fraunhofer's decoder. */
#include "core/audio/m4a_codec.h"

#include "fdk_config.h" /* first */
#include "aacdecoder_lib.h"

#include <stdlib.h>
#include <string.h>

#define MAX_FRAMES 2048u /* a packet with SBR */
#define MAX_INPUT  (2u * 768u) /* 6144 bits per channel */

typedef struct {
    M4aCodec codec; /* first */
    HANDLE_AACDECODER decoder;
    UINT flags;     /* for the next call */
    bool probing;
    bool mono_core; /* it makes stereo from mono: HE-AAC v2 */
    uint8_t input[MAX_INPUT];
    INT_PCM output[MAX_FRAMES * 2u];
} Aac;

static size_t aac_decode(M4aCodec *codec, size_t size) {
    Aac *aac = (Aac *)codec;
    UINT flags = aac->flags;
    if (size > 0u) {
        UCHAR *data = aac->input;
        UINT length = (UINT)size, left = length;
        if (aacDecoder_Fill(aac->decoder, &data, &length, &left) != AAC_DEC_OK) {
            return 0u;
        }
    } else {
        flags |= AACDEC_FLUSH;
    }
    aac->flags = 0u;
    AAC_DECODER_ERROR error =
        aacDecoder_DecodeFrame(aac->decoder, aac->output, MAX_FRAMES * 2, flags);
    const CStreamInfo *info = aacDecoder_GetStreamInfo(aac->decoder);
    if (!IS_OUTPUT_VALID(error) || !info || info->frameSize <= 0 || info->numChannels < 1 ||
        info->numChannels > 2 || info->sampleRate <= 0) {
        return 0u;
    }
    if (aac->probing) {
        codec->rate = (uint32_t)info->sampleRate;
        codec->channels = (uint32_t)info->numChannels;
        codec->packet_frames = (uint32_t)info->frameSize;
        codec->delay = info->outputDelay;
        aac->mono_core = info->aacNumChannels == 1 && info->numChannels == 2;
    } else if ((uint32_t)info->frameSize != codec->packet_frames ||
               (uint32_t)info->numChannels != codec->channels) {
        return 0u; /* a file does not change halfway */
    }
    return codec->packet_frames;
}

static void aac_get(const M4aCodec *codec, size_t first, float *out, size_t frames) {
    const INT_PCM *in = ((const Aac *)codec)->output + first * codec->channels;
    const float scale = 1.0f / 2147483648.0f;
    for (size_t left = frames * codec->channels; left > 0u; --left) {
        *out++ = (float)*in++ * scale;
    }
}

static void aac_reset(M4aCodec *codec) {
    Aac *aac = (Aac *)codec;
    (void)aacDecoder_SetParam(aac->decoder, AAC_TPDEC_CLEAR_BUFFER, 1);
    aac->flags = AACDEC_INTR | AACDEC_CLRHIST;
}

static void aac_close(M4aCodec *codec) {
    aacDecoder_Close(((Aac *)codec)->decoder);
    free(codec);
}

static uint32_t get_bits(const uint8_t *data, uint32_t size, uint32_t *at, uint32_t count) {
    uint32_t value = 0u;
    for (; count > 0u; --count, ++*at) {
        value = (value << 1) | (*at < 8u * size ? (data[*at / 8u] >> (7u - *at % 8u)) & 1u : 0u);
    }
    return value;
}

/* Whether this is what is in music files: mono or stereo AAC-LC, by itself or as
 * the core of HE-AAC. The decoder can do more, but not in the memory that
 * fdk_ram.cpp gives it. */
static bool is_supported(const uint8_t *config, uint32_t size) {
    enum { LC = 2, SBR = 5, PARAMETRIC_STEREO = 29 };
    uint32_t at = 0u;
    uint32_t type = get_bits(config, size, &at, 5u);
    if (get_bits(config, size, &at, 4u) == 15u) {
        at += 24u; /* the rate itself, not its number */
    }
    uint32_t channels = get_bits(config, size, &at, 4u);
    if (type == SBR || type == PARAMETRIC_STEREO) {
        if (get_bits(config, size, &at, 4u) == 15u) {
            at += 24u;
        }
        type = get_bits(config, size, &at, 5u);
    }
    return type == LC && (channels == 1u || channels == 2u);
}

M4aCodec *AacCodec_Open(const uint8_t *config, uint32_t size) {
    Aac *aac = is_supported(config, size) ? calloc(1u, sizeof(*aac)) : NULL;
    if (!aac) {
        return NULL;
    }
    M4aCodec *codec = &aac->codec;
    codec->input = aac->input;
    codec->input_room = sizeof(aac->input);
    codec->decode = aac_decode;
    codec->get = aac_get;
    codec->reset = aac_reset;
    codec->close = aac_close;

    UCHAR *data = (UCHAR *)config;
    const UINT length = size;
    aac->decoder = aacDecoder_Open(TT_MP4_RAW, 1);
    if (!aac->decoder || aacDecoder_ConfigRaw(aac->decoder, &data, &length) != AAC_DEC_OK ||
        aacDecoder_SetParam(aac->decoder, AAC_PCM_MAX_OUTPUT_CHANNELS, 2) != AAC_DEC_OK ||
        /* The audio buffer keeps samples in range, without the delay of a limiter. */
        aacDecoder_SetParam(aac->decoder, AAC_PCM_LIMITER_ENABLE, 0) != AAC_DEC_OK) {
        aac_close(codec);
        return NULL;
    }
    return codec;
}

bool AacCodec_Probe(M4aCodec *codec, size_t size) {
    Aac *aac = (Aac *)codec;
    aac->probing = true;
    bool good = aac_decode(codec, size) > 0u;
    aac->probing = false;
    /* SBR needs more history to reproduce transients after seeking. Eight
     * packets still gave a different tail on the untrimmed HE-AAC tone. */
    codec->warm_up = codec->packet_frames > 1024u ? 12u : 2u;
    if (aac->mono_core) {
        /* The first packet has the settings for stereo, which a reset forgets
         * and the file repeats only about once a second. Until then it would be
         * mono. In between, many packets only say what changes. */
        codec->intro = 2u;
        codec->warm_up = 20u;
    }
    aac_reset(codec);
    return good;
}
