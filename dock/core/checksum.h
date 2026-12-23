#ifndef DOCK_CHECKSUM_H
#define DOCK_CHECKSUM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SECTOR_SAMPLES 588u  /* stereo samples in one CD sector */
#define SECTOR_BYTES   2352u

/* The CRC-32 of zip files and of most rippers' logs. Start with 0. */
uint32_t Crc32(uint32_t crc, const void *data, size_t size);

/* AccurateRip's two checksums of a track. They leave out the edges of the disc,
 * which not every drive can read. */
typedef struct {
    uint32_t v1, v2;
    uint32_t position;    /* samples so far, counted from 1 */
    uint32_t from, to;    /* the samples that count, inclusive */
} AccurateRipSum;

void AccurateRip_Start(AccurateRipSum *sum, uint32_t sectors, bool first_track, bool last_track);
/* Each sample is one left-right pair as it lies on the disc. */
void AccurateRip_Add(AccurateRipSum *sum, const uint8_t *pcm, uint32_t samples);

#endif /* DOCK_CHECKSUM_H */
