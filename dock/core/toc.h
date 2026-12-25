#ifndef DOCK_TOC_H
#define DOCK_TOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* A disc's table of contents and the numbers that identify it. */

#define TOC_MAX_TRACKS  99u
#define SECTORS_PER_SECOND 75u
#define DISC_ID_LENGTH  28u

typedef struct {
    uint8_t number;
    bool data;
    bool pre_emphasis;
    uint32_t start;        /* sector, counted from the start of track 1's area */
    uint32_t sectors;      /* of audio; 0 for a data track */
} TocTrack;

typedef struct {
    uint8_t first, last;
    uint8_t count;         /* entries in track[], numbered first..last */
    uint8_t audio_tracks;
    TocTrack track[TOC_MAX_TRACKS];
    uint32_t leadout;      /* end of the disc */
    uint32_t audio_end;    /* end of the audio: earlier when a data session follows */
    uint32_t audio_sectors;
} Toc;

typedef struct {
    char musicbrainz[DISC_ID_LENGTH + 1u];
    uint8_t sha1[20];      /* the same, before it is spelled out */
    uint32_t freedb;
    uint32_t accuraterip[2];
} DiscIds;

/* `answer` is what READ TOC returns in format 0 with sector addresses. */
bool Toc_Parse(Toc *toc, const uint8_t *answer, size_t size);
/* The same from what a log has: `first`, `count` and `leadout`, and each track's `number`, `start` and `data`. */
bool Toc_Measure(Toc *toc);
void Toc_Identify(const Toc *toc, DiscIds *ids);

void Sha1(const uint8_t *data, size_t size, uint8_t digest[20]);

#endif /* DOCK_TOC_H */
