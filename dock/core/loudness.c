#include "loudness.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define STEP_SAMPLES 4410u     /* 100 ms; a block is four steps long */
#define FLOOR_LUFS   (-70.0f)
#define TARGET_LUFS  (-18.0f)  /* ReplayGain 2 */

/* ITU-R BS.1770 weighting at 44.1 kHz: a shelf for the head, then a high-pass. */
static const float SHELF[5] = { 1.5308412300503478f, -2.6509799951547297f, 1.1690790799215869f, -1.6636551132560204f, 0.7125954280732254f };
static const float PASS[5]  = { 1.0f, -2.0f, 1.0f, -1.9891696736297957f, 0.9891990357870394f };

void Loudness_Start(Loudness *meter, LoudnessHistogram *into) {
    memset(meter, 0, sizeof(*meter));
    memset(into, 0, sizeof(*into));
    meter->into = into;
}

static unsigned bin_of(float lufs) {
    float bin = (lufs - FLOOR_LUFS) * 10.0f;
    return bin < 0.0f ? 0u : bin >= (float)LOUDNESS_BINS ? LOUDNESS_BINS - 1u : (unsigned)bin;
}

static float energy_of(unsigned bin) {
    return powf(10.0f, (FLOOR_LUFS + ((float)bin + 0.5f) * 0.1f + 0.691f) * 0.1f);
}

static float lufs_of(float energy) {
    return -0.691f + 10.0f * log10f(energy);
}

static float filter(const float c[5], float *s, float x) {
    float y = c[0] * x + s[0];
    s[0] = c[1] * x - c[3] * y + s[1];
    s[1] = c[2] * x - c[4] * y;
    return y;
}

void Loudness_Add(Loudness *meter, const int16_t *stereo, uint32_t samples) {
    float sum = meter->step;
    for (uint32_t i = 0; i < samples; i++) {
        for (unsigned side = 0; side < 2u; side++) {
            int sample = *stereo++;
            unsigned size = (unsigned)(sample < 0 ? -sample : sample);
            if (size > meter->peak) {
                meter->peak = (uint16_t)size;
            }
            float *state = meter->state[side];
            float y = filter(PASS, state + 2, filter(SHELF, state, (float)sample * (1.0f / 32768.0f)));
            sum += y * y;
        }
        if (++meter->in_step == STEP_SAMPLES) {
            meter->energy[meter->steps++ % 4u] = sum;
            meter->in_step = 0;
            sum = 0.0f;
            if (meter->steps >= 4u) {
                const float *e = meter->energy;
                float block = (e[0] + e[1] + e[2] + e[3]) / (4.0f * (float)STEP_SAMPLES);
                if (block > 0.0f && lufs_of(block) >= FLOOR_LUFS) {
                    meter->into->blocks[bin_of(lufs_of(block))]++;
                }
            }
        }
    }
    meter->step = sum;
}

static float mean_from(const LoudnessHistogram *histogram, unsigned first) {
    float energy = 0.0f, blocks = 0.0f;
    for (unsigned bin = first; bin < LOUDNESS_BINS; bin++) {
        if (histogram->blocks[bin]) {
            energy += energy_of(bin) * (float)histogram->blocks[bin];
            blocks += (float)histogram->blocks[bin];
        }
    }
    return blocks > 0.0f ? lufs_of(energy / blocks) : FLOOR_LUFS;
}

float Loudness_Of(const LoudnessHistogram *histogram) {
    float all = mean_from(histogram, 0u);
    /* Quiet passages, more than 10 dB below the rest, do not count. */
    return all <= FLOOR_LUFS ? all : mean_from(histogram, bin_of(all - 10.0f));
}

void Loudness_Merge(LoudnessHistogram *into, const LoudnessHistogram *from) {
    for (unsigned bin = 0; bin < LOUDNESS_BINS; bin++) {
        into->blocks[bin] += from->blocks[bin];
    }
}

void Loudness_MergeFlat(LoudnessHistogram *into, float lufs, uint32_t blocks) {
    if (lufs > FLOOR_LUFS) {
        into->blocks[bin_of(lufs)] += blocks;
    }
}

void Loudness_Format(float lufs, uint16_t peak, char gain_text[10], char peak_text[9]) {
    /* The dock's newlib-nano has integer printf only. Round before splitting
     * off the fraction, so values near a whole dB carry correctly. */
    float gain = lufs > -69.0f ? TARGET_LUFS - lufs : 0.0f;
    unsigned hundredths = (unsigned)lroundf(fabsf(gain) * 100.0f);
    if (hundredths > 9999u) hundredths = 9999u;
    snprintf(gain_text, 10, "%c%02u.%02u dB", gain < 0 ? '-' : '+', hundredths / 100u, hundredths % 100u);
    /* 1000000 / 32768 = 15625 / 512, keeping the product within 32 bits. */
    unsigned millionths = (peak * 15625u + 256u) / 512u;
    snprintf(peak_text, 9, "%u.%06u", millionths / 1000000u, millionths % 1000000u);
}
