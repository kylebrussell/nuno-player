/* A made-up music disc in memory. */
#ifndef TEST_DISC_PCM_H
#define TEST_DISC_PCM_H

#include "sim_drive.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

/* Something like music: a few tones that change, and noise that never repeats. */
static inline uint8_t *make_pcm(uint32_t sectors) {
    uint8_t *pcm = malloc((size_t)sectors * 2352u);
    uint32_t noise = 12345u;
    for (uint32_t i = 0; i < sectors * 588u; i++) {
        double t = i / 44100.0, note = 220.0 * pow(2.0, (i / 22050u * 5u % 12u) / 12.0);
        for (unsigned side = 0; side < 2u; side++) {
            noise = noise * 1664525u + 1013904223u;
            double v = 6000 * sin(6.2831853 * note * t) + 2500 * sin(6.2831853 * note * (2.0 + side) * t) + (int32_t)noise / 2147483648.0 * 300;
            int16_t s = (int16_t)lrint(v);
            pcm[4u * i + 2u * side] = (uint8_t)s;
            pcm[4u * i + 2u * side + 1u] = (uint8_t)((uint16_t)s >> 8);
        }
    }
    return pcm;
}

static inline void load_disc(SimDrive *drive, const uint8_t *pcm, const uint32_t *start, unsigned tracks) {
    SimDrive_Init(drive);
    drive->pcm = pcm;
    drive->tracks = tracks;
    memcpy(drive->start, start, (tracks + 1u) * sizeof(*start));
}

#endif
