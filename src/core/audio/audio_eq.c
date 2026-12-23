#include "nuno/audio_eq.h"

#include <math.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <string.h>

/* --- Presets ---------------------------------------------------------- */

#define MAX_SECTIONS 4u

typedef enum { NONE, LOW_SHELF, PEAK, HIGH_SHELF } Shape;

typedef struct {
    Shape shape;
    float hz;
    float q;
    float db;
} Band;

typedef struct {
    const char *name;
    Band bands[MAX_SECTIONS];
} Preset;

#define LOW(hz, db)     { LOW_SHELF, hz, 0.7071f, db }
#define MID(hz, q, db)  { PEAK, hz, q, db }
#define HIGH(hz, db)    { HIGH_SHELF, hz, 0.7071f, db }

static const Preset s_presets[] = {
    { "Off",            { { NONE, 0.0f, 0.0f, 0.0f } } },
    { "Acoustic",       { LOW(100.0f, 3.5f), MID(2800.0f, 0.8f, 2.5f), HIGH(9000.0f, 2.0f) } },
    { "Bass Booster",   { LOW(130.0f, 6.0f) } },
    { "Bass Reducer",   { LOW(130.0f, -6.0f) } },
    { "Classical",      { LOW(90.0f, 3.0f), MID(700.0f, 0.7f, -1.5f), HIGH(7000.0f, 3.0f) } },
    { "Dance",          { MID(65.0f, 0.8f, 5.5f), MID(350.0f, 0.9f, -1.5f), MID(2500.0f, 0.7f, 3.0f),
                          HIGH(10000.0f, 1.5f) } },
    { "Electronic",     { LOW(80.0f, 4.5f), MID(500.0f, 0.9f, -2.0f), HIGH(8000.0f, 4.0f) } },
    { "Hip Hop",        { LOW(90.0f, 5.0f), MID(250.0f, 1.0f, 1.5f), MID(800.0f, 0.9f, -1.5f),
                          HIGH(9000.0f, 2.5f) } },
    { "Jazz",           { LOW(100.0f, 3.5f), MID(700.0f, 0.7f, -1.5f), HIGH(6500.0f, 3.0f) } },
    { "Latin",          { LOW(80.0f, 4.0f), MID(900.0f, 0.6f, -1.5f), HIGH(8500.0f, 4.0f) } },
    { "Loudness",       { LOW(75.0f, 6.0f), MID(2500.0f, 0.7f, -1.5f), HIGH(9500.0f, 4.0f) } },
    { "Piano",          { LOW(90.0f, 2.0f), MID(500.0f, 0.9f, 1.5f), MID(3200.0f, 0.8f, 3.0f),
                          HIGH(10000.0f, 1.5f) } },
    { "Pop",            { LOW(90.0f, -1.5f), MID(800.0f, 0.6f, 3.5f), HIGH(8000.0f, -1.5f) } },
    { "R&B",            { MID(70.0f, 0.8f, 6.0f), MID(600.0f, 0.9f, -2.0f), HIGH(6000.0f, 3.0f) } },
    { "Rock",           { LOW(110.0f, 4.5f), MID(800.0f, 0.8f, -1.5f), HIGH(5000.0f, 3.5f) } },
    { "Small Speakers", { LOW(160.0f, 5.5f), HIGH(4500.0f, -4.0f) } },
    { "Spoken Word",    { LOW(120.0f, -5.0f), MID(1800.0f, 0.6f, 4.5f), HIGH(9000.0f, -1.0f) } },
    { "Treble Booster", { HIGH(4500.0f, 6.0f) } },
    { "Treble Reducer", { HIGH(4500.0f, -6.0f) } },
    { "Vocal Booster",  { LOW(160.0f, -3.0f), MID(1200.0f, 0.6f, 4.0f), HIGH(10000.0f, -1.5f) } },
};
#define PRESET_COUNT (sizeof(s_presets) / sizeof(s_presets[0]))

static _Atomic size_t s_selected;

size_t AudioEq_Count(void) {
    return PRESET_COUNT;
}

const char *AudioEq_Name(size_t preset) {
    return preset < PRESET_COUNT ? s_presets[preset].name : "";
}

void AudioEq_Select(size_t preset) {
    if (preset < PRESET_COUNT) {
        atomic_store_explicit(&s_selected, preset, memory_order_relaxed);
    }
}

size_t AudioEq_Selected(void) {
    return atomic_load_explicit(&s_selected, memory_order_relaxed);
}

/* --- Filters ---------------------------------------------------------- */

/*
 * Each band is a second-order section, i.e. a biquad, but computed as a state
 * variable filter (Andrew Simper's form). The usual direct forms put their poles
 * at 1 - (tiny number) for bass at a high sample rate, and in single precision
 * most of the tiny number is lost, along with the bottom bits of the audio.
 */
typedef struct {
    float a1, a2, g; /* the filter */
    float m1, m2;    /* how much band-pass and low-pass to add to the input */
} Section;

typedef struct {
    size_t preset;
    uint32_t rate; /* 0: not set up */
    float level;
    size_t count;
    Section sections[MAX_SECTIONS];
    float memory[2][MAX_SECTIONS][2]; /* of each channel */
} Filter;

static Filter s_filters[2];
static Filter *s_current = &s_filters[0];
static Filter *s_next = &s_filters[1]; /* being faded in, if s_fading */
static bool s_fading;
static float s_fade; /* 0..1 */

#define FADES_PER_SECOND 25u
#define CHUNK_FRAMES     64u
#define SECTIONS_AT_ONCE 3u

/* The level is anything, as set_up() finds the right one. */
static Section design(const Band *band, float rate) {
    const float gain = powf(10.0f, band->db * (1.0f / 40.0f)); /* square root of it */
    float g = tanf(3.14159265f * band->hz / rate);
    float k = 1.0f / band->q;
    Section section = { 0 };
    if (band->shape == PEAK) {
        k /= gain;
        section.m1 = k * (gain * gain - 1.0f);
    } else if (band->shape == LOW_SHELF) {
        g /= sqrtf(gain);
        section.m1 = k * (gain - 1.0f);
        section.m2 = gain * gain - 1.0f;
    } else {
        g *= sqrtf(gain);
        section.m1 = k * (1.0f - gain) / gain;
        section.m2 = 1.0f / (gain * gain) - 1.0f;
    }
    section.a1 = 1.0f / (1.0f + g * (g + k));
    section.a2 = g * section.a1;
    section.g = g;
    return section;
}

/*
 * One channel of interleaved stereo through `count` sections. Always inlined, with
 * a count that is known: then everything stays in registers.
 */
static inline __attribute__((always_inline)) void run_sections(const Section *section, size_t count,
                                                               float (*memory)[2], float level,
                                                               float *sample, size_t frames) {
    Section s[SECTIONS_AT_ONCE];
    float ic1[SECTIONS_AT_ONCE], ic2[SECTIONS_AT_ONCE];
    for (size_t n = 0u; n < count; ++n) {
        s[n] = section[n];
        ic1[n] = memory[n][0];
        ic2[n] = memory[n][1];
    }
    for (; frames > 0u; --frames, sample += 2) {
        float v0 = *sample * level;
#pragma GCC unroll 3
        for (size_t n = 0u; n < count; ++n) {
            const float v1 = s[n].a1 * ic1[n] + s[n].a2 * (v0 - ic2[n]);
            const float half = s[n].g * v1;
            const float v2 = ic2[n] + half;
            ic1[n] = v1 + v1 - ic1[n];
            ic2[n] = v2 + half;
            v0 += s[n].m1 * v1 + s[n].m2 * v2;
        }
        *sample = v0;
    }
    for (size_t n = 0u; n < count; ++n) {
        /* Recover from damaged input instead of remembering it for ever. */
        bool sane = fabsf(ic1[n]) < 1e9f && fabsf(ic2[n]) < 1e9f;
        memory[n][0] = sane ? ic1[n] : 0.0f;
        memory[n][1] = sane ? ic2[n] : 0.0f;
    }
}

static void run_channel(Filter *filter, size_t channel, float *sample, size_t frames) {
    float level = filter->level;
    for (size_t n = 0u; n < filter->count; n += SECTIONS_AT_ONCE, level = 1.0f) {
        const Section *section = &filter->sections[n];
        float (*memory)[2] = &filter->memory[channel][n];
        switch (filter->count - n) {
            case 1: run_sections(section, 1u, memory, level, sample, frames); break;
            case 2: run_sections(section, 2u, memory, level, sample, frames); break;
            default: run_sections(section, 3u, memory, level, sample, frames); break;
        }
    }
}

static void run(Filter *filter, float *stereo, size_t frames) {
    run_channel(filter, 0u, stereo, frames);
    run_channel(filter, 1u, stereo + 1, frames);
}

/*
 * Set up a preset, at a level where it cannot clip. The most that a filter can
 * make of samples between -1 and 1 is the sum of the magnitudes of its impulse
 * response, which is measured here. (Its highest gain is not enough to go by:
 * shifting the parts of a signal against each other raises peaks as well.)
 */
static void set_up(Filter *filter, size_t preset, uint32_t rate) {
    memset(filter, 0, sizeof(*filter));
    filter->preset = preset;
    filter->rate = rate;
    filter->level = 1.0f;
    while (filter->count < MAX_SECTIONS && s_presets[preset].bands[filter->count].shape != NONE) {
        filter->sections[filter->count] = design(&s_presets[preset].bands[filter->count], (float)rate);
        filter->count++;
    }
    if (filter->count == 0u) {
        return;
    }

    float most = 0.0f, part, impulse = 1.0f;
    size_t window = 0u;
    do { /* a hundredth of a second at a time, until nothing much is left */
        part = 0.0f;
        for (size_t left = rate / 100u; left > 0u;) {
            float chunk[2u * CHUNK_FRAMES] = { impulse };
            size_t count = left < CHUNK_FRAMES ? left : CHUNK_FRAMES;
            impulse = 0.0f;
            run_channel(filter, 0u, chunk, count);
            for (size_t i = 0u; i < count; ++i) {
                part += fabsf(chunk[2u * i]);
            }
            left -= count;
        }
        most += part;
    } while (part > 1e-4f * most && ++window < 12u);
    memset(filter->memory, 0, sizeof(filter->memory));

    filter->level = 0.999f / most;
}

void AudioEq_Reset(void) {
    s_current->rate = 0u;
    s_fading = false;
}

void AudioEq_Process(float *stereo, size_t frames, uint32_t sample_rate) {
    const size_t selected = AudioEq_Selected();
    if (sample_rate == 0u) {
        return;
    }
    if (s_current->rate != sample_rate) {
        set_up(s_current, selected, sample_rate);
        s_fading = false;
    }
    if (!s_fading && selected != s_current->preset) {
        set_up(s_next, selected, sample_rate);
        s_fading = true;
        s_fade = 0.0f;
    }

    const float step = (float)FADES_PER_SECOND / (float)sample_rate;
    while (s_fading && frames > 0u) {
        float other[2u * CHUNK_FRAMES];
        size_t count = frames < CHUNK_FRAMES ? frames : CHUNK_FRAMES;
        memcpy(other, stereo, count * 2u * sizeof(float));
        run(s_current, stereo, count);
        run(s_next, other, count);
        for (size_t i = 0u; i < count; ++i) {
            stereo[2u * i] += (other[2u * i] - stereo[2u * i]) * s_fade;
            stereo[2u * i + 1u] += (other[2u * i + 1u] - stereo[2u * i + 1u]) * s_fade;
            s_fade = (s_fade + step < 1.0f) ? s_fade + step : 1.0f;
        }
        stereo += 2u * count;
        frames -= count;
        if (s_fade >= 1.0f) {
            Filter *done = s_current;
            s_current = s_next;
            s_next = done;
            s_fading = false;
        }
    }
    run(s_current, stereo, frames);
}
