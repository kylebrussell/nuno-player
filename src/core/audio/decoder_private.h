#ifndef NUNO_DECODER_PRIVATE_H
#define NUNO_DECODER_PRIVATE_H

#include "core/audio/upsampler.h"
#include "nuno/format_decoder.h"

#include <stdio.h>

/*
 * What format_decoder.c and the formats share. One backend per format reads
 * float frames at the file's own rate; format_decoder.c adds everything that is
 * the same for all of them: slow rates, gain, position and length.
 *
 * To add a format: write a backend, recognise the file in detect_audio_format()
 * and list the backend in backend_for_format().
 */
typedef struct DecoderBackend {
    /* Set source_rate, channels and source_length. On failure set last_error,
     * unless the file is simply not valid; close() follows either way. */
    bool (*open)(FormatDecoder *decoder);
    /* Interleaved frames. May return fewer than asked, 0 only at the end. */
    size_t (*read)(FormatDecoder *decoder, float *buffer, size_t frames);
    /* To a frame before the end. False if that did not work. */
    bool (*seek)(FormatDecoder *decoder, uint64_t frame);
    /* Free `state`. Must cope with an open() that stopped halfway. */
    void (*close)(FormatDecoder *decoder);
} DecoderBackend;

extern const DecoderBackend FlacBackend;
extern const DecoderBackend Mp3Backend;
extern const DecoderBackend PcmBackend;
extern const DecoderBackend M4aBackend;

struct FormatDecoder {
    /* For the backends */
    FILE *file;
    long file_size;
    long audio_start;       /* past any ID3v2 tag */
    void *state;            /* the backend's own */
    uint32_t channels;
    uint32_t source_rate;
    uint64_t source_length; /* frames, 0 if unknown */
    enum FormatDecoderError last_error;

    /* For format_decoder.c */
    const DecoderBackend *backend;
    bool initialized;
    bool at_end;            /* nothing more to read, until a seek */
    bool set_aside;         /* without file and memory; see make_room() */
    char *path;             /* to open the file again after that */
    FormatDecoder *next;    /* the other decoders that are open */
    unsigned factor;        /* output frames for each frame in the file */
    Upsampler *upsampler;   /* NULL if that is 1 */
    uint64_t position;      /* output frames */
    float gain;
    AudioFormatInfo format_info;
    DecoderConfig config;
};

/* Set last_error and return false. */
static inline bool decoder_fail(FormatDecoder *decoder, enum FormatDecoderError error) {
    decoder->last_error = error;
    return false;
}

#endif /* NUNO_DECODER_PRIVATE_H */
