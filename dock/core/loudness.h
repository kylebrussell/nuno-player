#ifndef DOCK_LOUDNESS_H
#define DOCK_LOUDNESS_H

#include <stdint.h>

/* How loud a 44.1 kHz stereo track sounds (EBU R 128), for the player's Sound Check. */

#define LOUDNESS_BINS 800u /* 0.1 dB each, from -70 LUFS up */

typedef struct {
    uint32_t blocks[LOUDNESS_BINS];
} LoudnessHistogram;

typedef struct {
    LoudnessHistogram *into;
    float state[2][4];     /* two filters for each channel */
    float energy[4];       /* the last four 100 ms steps */
    float step;
    uint32_t in_step, steps;
    uint16_t peak;         /* 32768 = full scale */
} Loudness;

void Loudness_Start(Loudness *meter, LoudnessHistogram *into);
void Loudness_Add(Loudness *meter, const int16_t *stereo, uint32_t samples);

/* In LUFS; below -69 if there was nothing to hear. */
float Loudness_Of(const LoudnessHistogram *histogram);
void Loudness_Merge(LoudnessHistogram *into, const LoudnessHistogram *from);
/* Adds a track of which only the result is known. */
void Loudness_MergeFlat(LoudnessHistogram *into, float lufs, uint32_t blocks);

/* Fixed-width ReplayGain values for patching the FLAC tags in place. */
void Loudness_Format(float lufs, uint16_t peak, char gain_text[10], char peak_text[9]);

#endif /* DOCK_LOUDNESS_H */
