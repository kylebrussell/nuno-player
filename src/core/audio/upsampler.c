#include "core/audio/upsampler.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

/*
 * A windowed sinc cut into one set of taps per output phase. The cut-off is
 * exactly half the source rate, so the first phase is a single 1: the original
 * samples pass through untouched and only those in between are computed.
 */
#define TAPS   32u          /* per phase */
#define BEFORE (TAPS / 2u - 1u) /* source frames used before the current one */
#define BLOCK  256u         /* source frames fetched at a time */
#define KAISER 6.8f         /* window shape: 70 dB */

struct Upsampler {
    unsigned factor;
    unsigned channels;
    unsigned phase;  /* of the next output frame */
    size_t at;       /* the source frame it falls on, in `frames` */
    size_t filled;   /* source frames in `frames` */
    size_t end;      /* where the source ran out, or SIZE_MAX */
    float *taps;     /* (factor - 1) * TAPS */
    float frames[];  /* (TAPS + BLOCK) * channels */
};

unsigned Upsampler_Factor(uint32_t rate) {
    static const uint32_t dac_rates[] = { 32000, 44100, 48000, 88200, 96000, 176400, 192000 };
    for (unsigned factor = 1u; factor <= 8u; ++factor) {
        for (size_t i = 0u; i < sizeof(dac_rates) / sizeof(dac_rates[0]); ++i) {
            if (rate > 0u && (uint64_t)rate * factor == dac_rates[i]) {
                return factor;
            }
        }
    }
    return 0u;
}

/* Modified Bessel function, for the window. */
static float bessel(float x) {
    float sum = 1.0f, term = 1.0f;
    for (float k = 1.0f; term > 1e-7f * sum; k += 1.0f) {
        term *= (x / (2.0f * k)) * (x / (2.0f * k));
        sum += term;
    }
    return sum;
}

static void make_taps(float *taps, unsigned phase, unsigned factor) {
    const float pi = 3.14159265f;
    const float offset = (float)phase / (float)factor;
    float sum = 0.0f;
    for (unsigned i = 0u; i < TAPS; ++i) {
        float t = (float)i - (float)BEFORE - offset; /* never 0 */
        float w = t * (2.0f / (float)TAPS);
        float window = bessel(KAISER * sqrtf(fmaxf(0.0f, 1.0f - w * w)));
        taps[i] = window * sinf(pi * t) / (pi * t);
        sum += taps[i];
    }
    for (unsigned i = 0u; i < TAPS; ++i) {
        taps[i] /= sum; /* all phases equally loud */
    }
}

Upsampler *Upsampler_Create(unsigned factor, unsigned channels) {
    size_t samples = (TAPS + BLOCK) * channels;
    Upsampler *up = malloc(sizeof(*up) + (samples + (factor - 1u) * TAPS) * sizeof(float));
    if (up) {
        up->factor = factor;
        up->channels = channels;
        up->taps = up->frames + samples;
        for (unsigned phase = 1u; phase < factor; ++phase) {
            make_taps(up->taps + (phase - 1u) * TAPS, phase, factor);
        }
        (void)Upsampler_Seek(up, 0u);
    }
    return up;
}

void Upsampler_Destroy(Upsampler *up) {
    free(up);
}

uint64_t Upsampler_Seek(Upsampler *up, uint64_t frame) {
    uint64_t source = frame / up->factor;
    size_t before = source < BEFORE ? (size_t)source : BEFORE;
    up->phase = (unsigned)(frame % up->factor);
    up->at = BEFORE;
    up->end = SIZE_MAX;
    /* Silence comes before the start; the rest is read again. */
    up->filled = BEFORE - before;
    memset(up->frames, 0, up->filled * up->channels * sizeof(float));
    return source - before;
}

/* Have everything that the current source frame needs in memory. */
static bool fetch(Upsampler *up, UpsamplerSource source, void *context) {
    while (up->filled <= up->at + TAPS / 2u) {
        if (up->end != SIZE_MAX) {
            return up->at < up->end;
        }
        size_t old = up->at - BEFORE;
        if (old > 0u && up->filled > old) {
            memmove(up->frames, up->frames + old * up->channels,
                    (up->filled - old) * up->channels * sizeof(float));
            up->filled -= old;
            up->at = BEFORE;
        }
        size_t room = TAPS + BLOCK - TAPS / 2u - up->filled;
        size_t got = source(context, up->frames + up->filled * up->channels, room);
        up->filled += got;
        if (got == 0u) { /* silence follows the end */
            up->end = up->filled;
            memset(up->frames + up->filled * up->channels, 0,
                   TAPS / 2u * up->channels * sizeof(float));
            up->filled += TAPS / 2u;
        }
    }
    return up->at < up->end;
}

size_t Upsampler_Read(Upsampler *up, UpsamplerSource source, void *context,
                      float *out, size_t frames) {
    const unsigned channels = up->channels;
    size_t done = 0u;
    while (done < frames && fetch(up, source, context)) {
        const float *now = up->frames + up->at * channels;
        for (; up->phase < up->factor && done < frames; ++up->phase, ++done) {
            if (up->phase == 0u) {
                memcpy(out, now, channels * sizeof(float));
                out += channels;
                continue;
            }
            const float *taps = up->taps + (up->phase - 1u) * TAPS;
            for (unsigned c = 0u; c < channels; ++c) {
                const float *in = now - BEFORE * channels + c;
                float sum = 0.0f;
                for (unsigned i = 0u; i < TAPS; ++i, in += channels) {
                    sum += taps[i] * *in;
                }
                *out++ = sum;
            }
        }
        if (up->phase == up->factor) {
            up->phase = 0u;
            up->at++;
        }
    }
    return done;
}
