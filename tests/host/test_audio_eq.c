/* The equaliser, checked against textbook curves worked out in double precision. */
#include "nuno/audio_eq.h"

#include "unity.h"

#include <complex.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define RESPONSE 40000
static float s_block[2 * RESPONSE];
static const uint32_t rates[] = { 32000, 44100, 48000, 88200, 96000, 176400, 192000 };
#define RATES (sizeof(rates) / sizeof(rates[0]))
#define ASSERT_NEAR(delta, expected, actual) \
    TEST_ASSERT_TRUE_MESSAGE(fabs((expected) - (actual)) <= (delta), AudioEq_Name(AudioEq_Selected()))

void setUp(void) {
    AudioEq_Select(0);
    AudioEq_Reset();
}
void tearDown(void) {}

/* Odd sizes, as the decoders deliver them. */
static void process(float *stereo, size_t frames, uint32_t rate) {
    for (size_t at = 0, step = 1; at < frames; at += step, step = step % 700 + 97) {
        AudioEq_Process(stereo + 2 * at, step < frames - at ? step : frames - at, rate);
    }
}

static void impulse_response(size_t preset, uint32_t rate) {
    AudioEq_Select(preset);
    AudioEq_Reset();
    memset(s_block, 0, sizeof(s_block));
    s_block[0] = 1.0f;
    s_block[1] = -0.5f;
    process(s_block, RESPONSE, rate);
}

static double gain_at(double hz, uint32_t rate) {
    double complex sum = 0.0;
    for (int i = 0; i < RESPONSE; ++i) {
        sum += s_block[2 * i] * cexp(-I * 2.0 * M_PI * hz * i / rate);
    }
    return 20.0 * log10(cabs(sum));
}

static void test_names(void) {
    TEST_ASSERT_EQUAL_UINT(20, AudioEq_Count());
    TEST_ASSERT_EQUAL_STRING("Off", AudioEq_Name(0));
    TEST_ASSERT_EQUAL_STRING("R&B", AudioEq_Name(13));
    TEST_ASSERT_EQUAL_STRING("Vocal Booster", AudioEq_Name(19));
    TEST_ASSERT_EQUAL_STRING("", AudioEq_Name(20));
    AudioEq_Select(3);
    AudioEq_Select(20);
    TEST_ASSERT_EQUAL_UINT(3, AudioEq_Selected());
}

static void test_off_changes_nothing(void) {
    static float copy[2 * RESPONSE];
    for (int i = 0; i < 2 * RESPONSE; ++i) {
        copy[i] = s_block[i] = (float)rand() / (float)RAND_MAX * 2.0f - 1.0f;
    }
    process(s_block, RESPONSE, 44100);
    TEST_ASSERT_EQUAL_MEMORY(copy, s_block, sizeof(copy));

    /* The same once a preset has been switched off again. */
    AudioEq_Select(4);
    process(s_block, RESPONSE / 2, 44100);
    AudioEq_Select(0);
    process(s_block, RESPONSE / 4, 44100);
    memcpy(s_block, copy, sizeof(copy));
    process(s_block, RESPONSE, 44100);
    TEST_ASSERT_EQUAL_MEMORY(copy, s_block, sizeof(copy));
}

/* What a preset does is the same at every rate. */
static void test_curves(void) {
    static const struct { const char *name; double low, high; } shelves[] = {
        { "Bass Booster", 6.0, 0.0 }, { "Bass Reducer", -6.0, 0.0 },
        { "Treble Booster", 0.0, 6.0 }, { "Treble Reducer", 0.0, -6.0 },
    };
    for (size_t preset = 1; preset < AudioEq_Count(); ++preset) {
        double at_44k[5] = {0};
        for (size_t r = 0; r < RATES; ++r) {
            static const double hz[5] = { 30.0, 100.0, 700.0, 3000.0, 9000.0 };
            impulse_response(preset, rates[r]);
            double reference = gain_at(1000.0, rates[r]);
            for (int i = 0; i < 5; ++i) {
                double gain = gain_at(hz[i], rates[r]) - reference;
                TEST_ASSERT_TRUE(fabs(gain) < 9.0);
                if (rates[r] == 44100) {
                    at_44k[i] = gain;
                } else if (r > 1) {
                    /* Treble is squeezed a little below half the sample rate. */
                    ASSERT_NEAR(i == 4 ? 0.8 : 0.1, at_44k[i], gain);
                }
            }
            for (size_t s = 0; s < 4; ++s) {
                if (strcmp(shelves[s].name, AudioEq_Name(preset)) == 0) {
                    double middle = gain_at(s < 2 ? 5000.0 : 200.0, rates[r]);
                    ASSERT_NEAR(0.1, shelves[s].low, gain_at(10.0, rates[r]) - middle);
                    ASSERT_NEAR(0.3, shelves[s].high,
                                              gain_at(rates[r] * 0.47, rates[r]) - middle);
                }
            }
        }
    }
}

/* Feed each preset the one signal that drives it hardest: its own impulse
 * response backwards, at full scale. It gets close to clipping but no further. */
static void test_nothing_can_clip(void) {
    static float worst[2 * RESPONSE];
    for (size_t preset = 1; preset < AudioEq_Count(); ++preset) {
        for (size_t r = 0; r < RATES; ++r) {
            impulse_response(preset, rates[r]);
            for (int i = 0; i < RESPONSE; ++i) {
                worst[2 * i] = s_block[2 * (RESPONSE - 1 - i)] < 0.0f ? -1.0f : 1.0f;
                worst[2 * i + 1] = s_block[2 * (RESPONSE - 1 - i) + 1] < 0.0f ? -1.0f : 1.0f;
            }
            AudioEq_Reset();
            process(worst, RESPONSE, rates[r]);
            float peak = 0.0f;
            for (int i = 0; i < 2 * RESPONSE; ++i) {
                peak = fmaxf(peak, fabsf(worst[i]));
            }
            TEST_ASSERT_TRUE_MESSAGE(peak <= 1.0f, AudioEq_Name(preset));
            TEST_ASSERT_TRUE_MESSAGE(peak > 0.99f, AudioEq_Name(preset));
        }
        impulse_response(preset, 44100);
        printf("  %-15s level at 1 kHz %5.1f dB\n", AudioEq_Name(preset), gain_at(1000.0, 44100));
    }
}

/* Going through all presets while a low note plays must not add a step that the
 * note itself does not have. */
static void test_switching_does_not_click(void) {
    for (size_t r = 0; r < RATES; ++r) {
        AudioEq_Select(0);
        AudioEq_Reset();
        const float angle = 2.0f * (float)M_PI * 50.0f / (float)rates[r];
        float before[2] = {0}, steepest = 0.0f, bend = 0.0f, slope = 0.0f;
        size_t n = 0;
        for (size_t preset = 1; preset <= AudioEq_Count(); ++preset) {
            for (int block = 0; block < 12; ++block) {
                float stereo[1024];
                for (size_t i = 0; i < 512; ++i, ++n) {
                    stereo[2 * i] = stereo[2 * i + 1] = sinf(angle * (float)(n % rates[r]));
                }
                if (block == 0) {
                    AudioEq_Select(preset % AudioEq_Count());
                }
                AudioEq_Process(stereo, 512, rates[r]);
                for (size_t i = 0; i < 512; ++i) {
                    float step = stereo[2 * i] - before[0];
                    if (n > 512 || i > 1) {
                        steepest = fmaxf(steepest, fabsf(step));
                        bend = fmaxf(bend, fabsf(step - slope));
                    }
                    slope = step;
                    before[0] = stereo[2 * i];
                }
            }
        }
        TEST_ASSERT_TRUE(steepest < 1.3f * angle);
        TEST_ASSERT_TRUE(bend < 0.15f * angle);
    }
}

static void test_recovers_from_nonsense(void) {
    AudioEq_Select(5);
    for (int i = 0; i < 2000; ++i) {
        s_block[i] = (i % 3) ? NAN : INFINITY;
    }
    AudioEq_Process(s_block, 1000, 44100);
    memset(s_block, 0, sizeof(s_block));
    AudioEq_Process(s_block, 1000, 44100);
    AudioEq_Process(s_block, 1000, 44100);
    for (int i = 0; i < 2000; ++i) {
        TEST_ASSERT_TRUE(fabsf(s_block[i]) < 1e-3f);
    }
}

/* Quiet bass at a high rate is where single precision is short of bits. */
static void test_noise_floor(void) {
    AudioEq_Select(2);
    AudioEq_Reset();
    const double w = 2.0 * M_PI * 40.0 / 192000.0;
    for (int i = 0; i < RESPONSE; ++i) {
        s_block[2 * i] = s_block[2 * i + 1] = (float)(0.9 * sin(w * i));
    }
    process(s_block, RESPONSE, 192000);
    /* Fit the sine over whole periods after settling; the rest is noise. */
    double s = 0, c = 0, noise = 0;
    int start = RESPONSE - 6 * 4800;
    for (int i = start; i < RESPONSE; ++i) {
        s += s_block[2 * i] * sin(w * i);
        c += s_block[2 * i] * cos(w * i);
    }
    s /= 3 * 4800;
    c /= 3 * 4800;
    for (int i = start; i < RESPONSE; ++i) {
        noise += pow(s_block[2 * i] - s * sin(w * i) - c * cos(w * i), 2);
    }
    double db = 10.0 * log10(noise / (6 * 4800) / ((s * s + c * c) / 2));
    printf("  noise and distortion %.1f dB\n", db);
    TEST_ASSERT_TRUE(db < -118.0);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_names);
    RUN_TEST(test_off_changes_nothing);
    RUN_TEST(test_curves);
    RUN_TEST(test_nothing_can_clip);
    RUN_TEST(test_switching_does_not_click);
    RUN_TEST(test_recovers_from_nonsense);
    RUN_TEST(test_noise_floor);
    return UNITY_END();
}
