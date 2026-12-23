#ifndef NUNO_MP4_FILE_H
#define NUNO_MP4_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/*
 * MP4 and M4A files: a tree of boxes. The first audio track is what counts;
 * chapters, cover art and video are ignored. Tables can hold an entry for each
 * of a long audiobook's million packets, so they stay in the file and are read
 * a little at a time.
 */

typedef enum {
    MP4_OTHER,     /* a codec that we cannot play */
    MP4_PROTECTED, /* encrypted (DRM) */
    MP4_AAC,
    MP4_ALAC,
} Mp4Codec;

/* A piece of the file in memory. */
typedef struct {
    long at;
    size_t size;
    uint8_t data[256];
} Mp4Window;

typedef struct {
    long at; /* of the first entry */
    uint32_t count;
} Mp4Table;

typedef struct {
    FILE *file;
    long file_size;
    Mp4Codec codec;
    uint32_t channels;      /* as the file has it; the codec knows better */
    uint8_t config[64];     /* what the codec needs to know */
    uint32_t config_size;
    uint32_t timescale;     /* units per second in the fields below */
    uint64_t duration;      /* of all packets */
    uint64_t delay;         /* what the encoder added in front... */
    uint64_t length;        /* ...of the music; 0 if unknown */
    uint32_t packets;
    Mp4Table chunk_runs;    /* stsc */
    Mp4Table sizes;         /* stsz */
    Mp4Table chunks;        /* stco or co64 */
    uint32_t fixed_size;    /* of every packet, or 0 */
    bool long_offsets;
    long tags, tags_end;    /* the contents of ilst */
} Mp4File;

/* `start` is where the first box is. False if there is no audio in the file, or
 * if it is broken. A codec that cannot be played is not a failure. */
bool Mp4File_Read(FILE *file, long start, long file_size, Mp4File *mp4);

/* --- Packets ------------------------------------------------------------- */

typedef struct {
    const Mp4File *mp4;
    uint32_t packet;                     /* the next one */
    uint32_t chunk, in_chunk;            /* where it is: the chunk's number, */
    uint32_t chunk_packets;              /* how many packets that holds, */
    long at;                             /* and the place in the file */
    uint32_t run, run_end;               /* entry of stsc, and where it ends */
    Mp4Window chunk_runs, sizes, chunks;
} Mp4Packets;

void Mp4Packets_Start(Mp4Packets *packets, const Mp4File *mp4);
bool Mp4Packets_Seek(Mp4Packets *packets, uint32_t packet);
/* Where the next packet is. False at the end, or if the tables are wrong. */
bool Mp4Packets_Next(Mp4Packets *packets, long *at, uint32_t *size);

/* --- Tags ----------------------------------------------------------------- */

typedef struct {
    uint32_t type;    /* such as MP4_BOX('\251','n','a','m') */
    char name[32];    /* for a type of '----' */
    uint32_t format;  /* 1 is UTF-8, 13 JPEG, 14 PNG, 0 or 21 a number */
    long at;
    uint32_t size;
    uint32_t boxes;   /* looked at so far */
} Mp4Tag;

#define MP4_BOX(a, b, c, d) \
    ((uint32_t)(uint8_t)(a) << 24 | (uint32_t)(b) << 16 | (uint32_t)(c) << 8 | (uint32_t)(d))

/* The next tag from *at on, which starts out as mp4->tags. `tag` starts out
 * empty: it counts, so that a damaged file does not keep us busy for ever. */
bool Mp4File_NextTag(const Mp4File *mp4, long *at, Mp4Tag *tag);

#endif /* NUNO_MP4_FILE_H */
