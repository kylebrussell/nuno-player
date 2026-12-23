#ifndef NUNO_PCM_FILE_H
#define NUNO_PCM_FILE_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

/* The layout of WAV and AIFF files, for the decoder and the tag reader. */

typedef enum {
    PCM_LITTLE = 0,
    PCM_BIG = 1,      /* most significant byte first */
    PCM_UNSIGNED = 2, /* 8-bit samples only */
    PCM_FLOAT = 4,    /* 32-bit samples only */
} PcmFormat;

typedef struct {
    unsigned format; /* PcmFormat flags */
    uint32_t sample_bytes; /* 1..4; shorter samples are left-justified in them */
    uint32_t channels;
    uint32_t rate;
    uint64_t frames;
    long data;
    /* Chunks with tags; 0 if there are none. */
    long id3;
    long info, info_end;     /* the entries of WAV's LIST INFO */
    long name, author;       /* AIFF: the chunk headers */
} PcmFile;

/* Whether a file with these first 12 bytes is worth a try. */
bool PcmFile_Recognise(const uint8_t *header, bool *aiff);

/* `start` is where the RIFF or FORM header is. False unless the file holds
 * uncompressed audio that can be played. */
bool PcmFile_Read(FILE *file, long start, long file_size, PcmFile *pcm);

#endif /* NUNO_PCM_FILE_H */
