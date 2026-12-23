#ifndef NUNO_MP3_FRAME_H
#define NUNO_MP3_FRAME_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

/* MPEG audio frame headers and the Xing, LAME and VBRI information that
 * encoders put in the first frame. Shared by the decoder and the tag reader, so
 * that both come to the same length. */

#define MP3_MAX_FRAME_BYTES 1732u /* the longest is Layer II, 384 kbit/s at 32 kHz */

typedef struct {
    uint32_t rate;
    uint32_t samples;  /* per frame and channel */
    uint32_t bitrate;  /* bit/s */
    uint32_t bytes;    /* including any padding */
    uint32_t channels;
    uint32_t side_end; /* where the main data starts, and a Xing header would be */
    bool padded;
} Mp3Frame;

/* False unless the four bytes are a valid header (of a known bit rate). */
bool Mp3Frame_Parse(const uint8_t *header, Mp3Frame *frame);

/* Whether two headers can belong to one stream: same version, layer and rate. */
bool Mp3Frame_SameStream(const uint8_t *a, const uint8_t *b);

/* The layout of a whole file, worked out from its first few kilobytes. */
typedef struct {
    Mp3Frame frame;        /* the first one that holds audio */
    uint8_t header[4];
    long first;            /* offset of the first frame that holds audio */
    long end;              /* where the audio ends, before any tags */
    uint64_t frames;       /* MPEG frames of audio; estimated if not `counted` */
    bool counted;          /* the encoder wrote down how many frames there are */
    bool constant;         /* bit rate */
    bool has_delay;        /* the two fields below are known */
    uint32_t delay;        /* samples the encoder added in front... */
    uint32_t padding;      /* ...and at the end, if `counted` */
    uint32_t average_num;  /* bytes per frame at a constant rate, as a fraction */
    uint32_t average_den;
    bool has_toc;          /* Xing: file position at each percent, in 1/256 */
    uint8_t toc[100];
    uint32_t toc_bytes;
    long toc_start;
    long vbri_table;       /* VBRI: offset of its table, 0 if there is none */
    uint16_t vbri_entries;
    uint16_t vbri_scale;
    uint16_t vbri_entry_bytes;
    uint16_t vbri_entry_frames;
} Mp3Layout;

/* `start` is past any ID3v2 tag. False if no MPEG audio is found near it. */
bool Mp3Layout_Read(FILE *file, long start, long file_size, Mp3Layout *layout);

/* Samples that a decoder adds to the encoder's delay (LAME's convention). */
#define MP3_DECODER_DELAY 529u

/* Sample frames of music, without what the encoder added. */
uint64_t Mp3Layout_Length(const Mp3Layout *layout);

#endif /* NUNO_MP3_FRAME_H */
