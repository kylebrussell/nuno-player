/*
 * The inner loops of Apple Lossless, in place of ag_dec.c, the usual case of
 * dp_dec.c and one function of ALACBitUtilities.c in Apple's decoder: with those,
 * 24 bits at 192 kHz would take more than the whole processor. For example, they
 * look for the first bit that is set one bit at a time.
 *
 * They do not check what they read against the size of a packet at every step. If
 * it is damaged they may read up to 16 bytes past its end, and alac_codec.cpp has
 * room for that.
 */
#include "ALACAudioTypes.h"

#define BitBufferRead BitBufferReadOriginal
#include "ALACBitUtilities.c"
#undef BitBufferRead

#include "aglib.h"
#include "dplib.h"

#include <stdbool.h>
#include <string.h>

/* At least 25 bits, at the top. */
static inline uint32_t bits_at(const uint8_t *data, uint32_t at) {
    uint32_t word;
    memcpy(&word, data + at / 8u, sizeof(word));
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    word = __builtin_bswap32(word);
#endif
    return word << (at % 8u);
}

/* 1 to 16 bits. */
uint32_t BitBufferRead(BitBuffer *stream, uint8_t count) {
    uint32_t value = bits_at(stream->cur, stream->bitIndex) >> (32u - count);
    BitBufferAdvance(stream, count);
    return value;
}

/* --- From bits to what the predictor got wrong --------------------------- */

/*
 * Numbers are stored as adaptive Golomb-Rice codes: a run of ones, a zero, and k
 * more bits, where k follows from the average of the numbers before. A run of 9
 * means that the number itself follows. Once the average is almost nothing, every
 * number is followed by a count of zeros.
 */
#define LONGEST_RUN 9u
#define RUN_BITS    16u /* of a count of zeros that is stored as it is */

void set_ag_params(AGParamRecPtr params, uint32_t m, uint32_t p, uint32_t k, uint32_t f, uint32_t s,
                   uint32_t maxrun) {
    params->mb = params->mb0 = m;
    params->pb = p;
    params->kb = k;
    params->wb = (1u << k) - 1u;
    params->qb = QB - p;
    params->fw = f;
    params->sw = s;
    params->maxrun = maxrun;
}

void set_standard_ag_params(AGParamRecPtr params, uint32_t fullwidth, uint32_t sectorwidth) {
    set_ag_params(params, MB0, PB0, KB0, fullwidth, sectorwidth, MAX_RUN_DEFAULT);
}

static inline uint32_t zeros(uint32_t value) {
    return value ? (uint32_t)__builtin_clz(value) : 32u;
}

/* What follows a run of 9: 1 to 32 bits. */
static uint32_t whole_number(const uint8_t *data, uint32_t *at, uint32_t bits) {
    uint32_t from = *at + LONGEST_RUN;
    uint32_t high = bits_at(data, from) >> 16, low = bits_at(data, from + 16u) >> 16;
    *at = from + bits;
    return ((high << 16) | low) >> (32u - bits);
}

/* The other numbers. `factor` is 2^k - 1, or less for a count of zeros. */
static inline uint32_t small_number(uint32_t word, uint32_t *at, uint32_t run, uint32_t factor, uint32_t k) {
    /* The last of the k bits is only there if the others are not all zero. */
    uint32_t rest = (word << (run + 1u)) >> (32u - k);
    *at += run + k + (rest >= 2u);
    return run * factor + (rest >= 2u ? rest - 1u : 0u);
}

/* Each of the `count` numbers has up to `bits` bits. */
int32_t dyn_decomp(AGParamRecPtr params, BitBuffer *stream, int32_t *out, int32_t count, int32_t bits,
                   uint32_t *bits_read) {
    const uint8_t *data = stream->cur;
    const uint32_t start = stream->bitIndex;
    const uint32_t end = stream->cur < stream->end ? (uint32_t)(stream->end - stream->cur) * 8u : 0u;
    const uint32_t rate = params->pb, most_k = params->kb;
    uint32_t at = start, average = params->mb0, after_zeros = 0u;
    int32_t *const out_end = out + count;
    int32_t status = ALAC_noErr;

    while (out < out_end) {
        if (at >= end) {
            status = kALAC_ParamError;
            break;
        }
        uint32_t word = bits_at(data, at), run = zeros(~word);
        uint32_t k = 31u - zeros((average >> QBSHIFT) + 3u);
        k = k < most_k ? k : most_k;
        uint32_t number;
        if (run >= LONGEST_RUN) {
            number = whole_number(data, &at, (uint32_t)bits);
        } else if (k == 1u) {
            number = run;
            at += run + 1u;
        } else {
            number = small_number(word, &at, run, (1u << k) - 1u, k);
        }

        /* A number that could have been a count of zeros is known not to be 0. The
         * lowest bit is the sign. */
        uint32_t value = number + after_zeros;
        uint32_t half = (value + 1u) >> 1;
        *out++ = (int32_t)((value & 1u) ? 0u - half : half);

        average = number > 0xFFFFu ? 0xFFFFu : rate * value + average - ((rate * average) >> QBSHIFT);
        after_zeros = 0u;

        if ((average << MMULSHIFT) < QB && out < out_end) {
            k = zeros(average) - BITOFF + ((average + MOFF) >> MDENSHIFT);
            word = bits_at(data, at);
            run = zeros(~word);
            uint32_t skipped = run >= LONGEST_RUN
                                   ? whole_number(data, &at, RUN_BITS)
                                   : small_number(word, &at, run, ((1u << k) - 1u) & params->wb, k);
            if (skipped > (uint32_t)(out_end - out)) {
                status = kALAC_ParamError;
                break;
            }
            memset(out, 0, skipped * sizeof(*out));
            out += skipped;
            after_zeros = skipped < 0xFFFFu;
            average = 0u;
        }
    }

    *bits_read = at - start;
    BitBufferAdvance(stream, at - start);
    return stream->cur <= stream->end ? status : (int32_t)kALAC_ParamError;
}

/* --- And from there to audio ----------------------------------------------- */

/* Apple's, for what encoders do not make. */
void unpc_block_any(int32_t *errors, int32_t *out, int32_t count, int16_t *coefs, int32_t order,
                    uint32_t bits, uint32_t scale);

/*
 * One step of learning: moves a weight by one, and takes off the error what that
 * makes up for. True when there is nothing left of it.
 */
static inline __attribute__((always_inline)) bool learn(int32_t *weight, int32_t step, int32_t part,
                                                        uint32_t scale, bool up, int32_t *error) {
    const int32_t negative = step >> 31;
    const int32_t direction = negative | (int32_t)((0u - (uint32_t)step) >> 31);
    const int32_t size = (step ^ negative) - negative;
    if (up) {
        *weight = (int16_t)(*weight - direction);
        *error -= part * (size >> scale);
        return *error <= 0;
    }
    *weight = (int16_t)(*weight + direction);
    *error -= part * (-size >> scale);
    return *error >= 0;
}

/*
 * A sample is predicted from the four before it, relative to the one before those.
 * The weights then learn from the error, that of the oldest sample first. Sums may
 * wrap around, as in the original.
 */
void unpc_block(int32_t *errors, int32_t *out, int32_t count, int16_t *coefs, int32_t order, uint32_t bits,
                uint32_t scale) {
    if (order != 4 || count <= 5 || scale == 0u) {
        unpc_block_any(errors, out, count, coefs, order, bits, scale);
        return;
    }
    const uint32_t unused = 32u - bits;
    int32_t w0 = coefs[0], w1 = coefs[1], w2 = coefs[2], w3 = coefs[3];
    out[0] = errors[0];
    for (int32_t j = 1; j <= 4; ++j) {
        out[j] = (int32_t)((uint32_t)(errors[j] + out[j - 1]) << unused) >> unused;
    }

    const int32_t *const end = out + count - 5;
    for (errors += 5; out < end; ++out) {
        const int32_t base = out[0];
        int32_t sum = (1 << scale >> 1) - (w0 + w1 + w2 + w3) * base;
        sum += w3 * out[1];
        sum += w2 * out[2];
        sum += w1 * out[3];
        sum += w0 * out[4];
        int32_t error = *errors++;
        out[5] = (int32_t)((uint32_t)(error + base + (sum >> scale)) << unused) >> unused;

        if (error > 0) {
            if (!learn(&w3, base - out[1], 1, scale, true, &error) &&
                !learn(&w2, base - out[2], 2, scale, true, &error) &&
                !learn(&w1, base - out[3], 3, scale, true, &error)) {
                learn(&w0, base - out[4], 4, scale, true, &error);
            }
        } else if (error < 0) {
            if (!learn(&w3, base - out[1], 1, scale, false, &error) &&
                !learn(&w2, base - out[2], 2, scale, false, &error) &&
                !learn(&w1, base - out[3], 3, scale, false, &error)) {
                learn(&w0, base - out[4], 4, scale, false, &error);
            }
        }
    }
    coefs[0] = (int16_t)w0;
    coefs[1] = (int16_t)w1;
    coefs[2] = (int16_t)w2;
    coefs[3] = (int16_t)w3;
}
