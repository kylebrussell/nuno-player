#include "image_private.h"

#include <string.h>

/*
 * The smaller sizes use only the low frequencies: an n-point inverse DCT of the
 * first n coefficients is the block at n/8 of its size, without aliasing.
 *
 * With a(0) = 1 and a(u) = sqrt(2), a pixel is, at every size,
 *     1/8 sum a(u) a(v) F(u,v) cos((2x+1) u pi / 2n) cos((2y+1) v pi / 2n)
 *
 * Arithmetic is unsigned because a damaged file can hold coefficients of any
 * size: they wrap around, where signed ones would be undefined behaviour.
 */
#define FIX(x) ((uint32_t)(int32_t)((x) * 8192.0f + ((x) < 0.0f ? -0.5f : 0.5f)))
#define FIX_BITS 13
#define EXTRA_BITS 2 /* kept between the two passes */

static inline uint32_t shift_down(uint32_t value, int bits) {
    return (uint32_t)((int32_t)value >> bits);
}

/* `value` is a sample with `bits` of fraction, before 128 is added. */
static inline uint8_t to_sample(uint32_t value, int bits) {
    int32_t sample = (int32_t)(value + (128u << bits) + (1u << (bits - 1))) >> bits;
    return (uint8_t)(sample < 0 ? 0 : sample > 255 ? 255 : sample);
}

/* Eight points, by the method of Loeffler, Ligtenberg and Moschytz. */
static inline void idct8(const uint32_t in[8], uint32_t out[8]) {
    uint32_t z = (in[2] + in[6]) * FIX(0.541196100f);
    uint32_t even2 = z - in[6] * FIX(1.847759065f);
    uint32_t even3 = z + in[2] * FIX(0.765366865f);
    uint32_t even0 = (in[0] + in[4]) << FIX_BITS;
    uint32_t even1 = (in[0] - in[4]) << FIX_BITS;
    uint32_t a0 = even0 + even3, a3 = even0 - even3;
    uint32_t a1 = even1 + even2, a2 = even1 - even2;

    uint32_t z1 = (in[7] + in[1]) * FIX(0.899976223f);
    uint32_t z2 = (in[5] + in[3]) * FIX(2.562915447f);
    uint32_t z3 = in[7] + in[3];
    uint32_t z4 = in[5] + in[1];
    uint32_t z5 = (z3 + z4) * FIX(1.175875602f);
    z3 = z5 - z3 * FIX(1.961570560f);
    z4 = z5 - z4 * FIX(0.390180644f);
    uint32_t b3 = in[7] * FIX(0.298631336f) - z1 + z3;
    uint32_t b2 = in[5] * FIX(2.053119869f) - z2 + z4;
    uint32_t b1 = in[3] * FIX(3.072711026f) - z2 + z3;
    uint32_t b0 = in[1] * FIX(1.501321110f) - z1 + z4;

    out[0] = a0 + b0;
    out[7] = a0 - b0;
    out[1] = a1 + b1;
    out[6] = a1 - b1;
    out[2] = a2 + b2;
    out[5] = a2 - b2;
    out[3] = a3 + b3;
    out[4] = a3 - b3;
}

static void inverse8(const int32_t block[64], uint8_t *out, size_t stride) {
    uint32_t work[64]; /* the columns, turned into rows */
    uint32_t in[8], result[8];
    for (int x = 0; x < 8; ++x) {
        uint32_t any = 0u;
        for (int y = 0; y < 8; ++y) {
            in[y] = (uint32_t)block[8 * y + x];
            any |= y > 0 ? in[y] : 0u;
        }
        if (any == 0u) {
            for (int y = 0; y < 8; ++y) {
                work[8 * y + x] = in[0] << EXTRA_BITS;
            }
            continue;
        }
        idct8(in, result);
        for (int y = 0; y < 8; ++y) {
            work[8 * y + x] = shift_down(result[y] + (1u << (FIX_BITS - EXTRA_BITS - 1)),
                                         FIX_BITS - EXTRA_BITS);
        }
    }
    for (int y = 0; y < 8; ++y, out += stride) {
        idct8(work + 8 * y, result);
        for (int x = 0; x < 8; ++x) {
            out[x] = to_sample(result[x], FIX_BITS + EXTRA_BITS + 3);
        }
    }
}

static inline void idct4(uint32_t in0, uint32_t in1, uint32_t in2, uint32_t in3, uint32_t out[4]) {
    uint32_t even0 = (in0 + in2) << FIX_BITS, even1 = (in0 - in2) << FIX_BITS;
    uint32_t odd0 = in1 * FIX(1.306562965f) + in3 * FIX(0.541196100f);
    uint32_t odd1 = in1 * FIX(0.541196100f) - in3 * FIX(1.306562965f);
    out[0] = even0 + odd0;
    out[1] = even1 + odd1;
    out[2] = even1 - odd1;
    out[3] = even0 - odd0;
}

static void inverse4(const int32_t block[64], uint8_t *out, size_t stride) {
    uint32_t work[16], result[4];
    for (int x = 0; x < 4; ++x) {
        idct4((uint32_t)block[x], (uint32_t)block[8 + x], (uint32_t)block[16 + x],
              (uint32_t)block[24 + x], result);
        for (int y = 0; y < 4; ++y) {
            work[4 * y + x] = shift_down(result[y] + (1u << (FIX_BITS - EXTRA_BITS - 1)),
                                         FIX_BITS - EXTRA_BITS);
        }
    }
    for (int y = 0; y < 4; ++y, out += stride) {
        const uint32_t *row = work + 4 * y;
        idct4(row[0], row[1], row[2], row[3], result);
        for (int x = 0; x < 4; ++x) {
            out[x] = to_sample(result[x], FIX_BITS + EXTRA_BITS + 3);
        }
    }
}

static void inverse2(const int32_t block[64], uint8_t *out, size_t stride) {
    uint32_t a = (uint32_t)block[0] + (uint32_t)block[8], b = (uint32_t)block[1] + (uint32_t)block[9];
    uint32_t c = (uint32_t)block[0] - (uint32_t)block[8], d = (uint32_t)block[1] - (uint32_t)block[9];
    out[0] = to_sample(a + b, 3);
    out[1] = to_sample(a - b, 3);
    out[stride] = to_sample(c + d, 3);
    out[stride + 1u] = to_sample(c - d, 3);
}

void ImageJpeg_InverseDct(const int32_t block[64], int n, uint8_t *out, size_t stride) {
    switch (n) {
        case 8:  inverse8(block, out, stride); break;
        case 4:  inverse4(block, out, stride); break;
        case 2:  inverse2(block, out, stride); break;
        default: out[0] = to_sample((uint32_t)block[0], 3); break;
    }
}
