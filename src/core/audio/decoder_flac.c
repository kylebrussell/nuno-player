/* FLAC through libFLAC. */
#include "core/audio/decoder_private.h"

#include "FLAC/stream_decoder.h"

#include <stdlib.h>
#include <string.h>

#define STREAMINFO_BYTES 34u
#define HEAD_BYTES       (4u + 4u + STREAMINFO_BYTES + 4u)
#define MAX_SEEK_BYTES   (18 * 4096) /* libFLAC loads the whole table */

typedef struct {
    FLAC__StreamDecoder *flac;

    /*
     * libFLAC reads its way through all metadata, and cover art can be megabytes
     * long: enough to interrupt the music when the next track is opened. So it is
     * shown a file without: the marker and STREAMINFO from `head`, the seek table
     * if there is one, then the audio.
     */
    uint8_t head[HEAD_BYTES];
    long head_size;
    long table_at, table_size;
    long audio_at;
    long at;       /* position in the file that libFLAC sees */
    long file_at;  /* where the real one is, -1 if unknown */

    /*
     * The block being played, in libFLAC's own memory: it stays there until the
     * next call into the library, so there is no need for a copy (up to 128 KB).
     * To replace a damaged frame the library first passes on silence that it does
     * free straight away. That is only counted.
     */
    const FLAC__int32 *block[FLAC__MAX_CHANNELS];
    size_t block_at, block_frames;
    size_t silence;
    float scale;
    bool ended;
} FlacState;

/* --- The file, without its metadata ------------------------------------ */

static long shown_size(const FormatDecoder *decoder, const FlacState *s) {
    return s->head_size + s->table_size + (decoder->file_size - s->audio_at);
}

static FLAC__StreamDecoderReadStatus on_read(const FLAC__StreamDecoder *flac, FLAC__byte buffer[],
                                             size_t *bytes, void *context) {
    (void)flac;
    FormatDecoder *decoder = context;
    FlacState *s = decoder->state;
    size_t wanted = *bytes;
    long at = s->at, left;

    *bytes = 0u;
    if (at < s->head_size) {
        left = s->head_size - at;
        *bytes = wanted < (size_t)left ? wanted : (size_t)left;
        memcpy(buffer, s->head + at, *bytes);
        s->at += (long)*bytes;
        return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
    }
    at -= s->head_size;
    if (at < s->table_size) {
        left = s->table_size - at;
        at += s->table_at;
    } else {
        at += s->audio_at - s->table_size;
        left = decoder->file_size - at;
    }
    if (left <= 0) {
        return FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
    }
    if (at != s->file_at && fseek(decoder->file, at, SEEK_SET) != 0) {
        s->file_at = -1;
        return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
    }
    *bytes = fread(buffer, 1u, wanted < (size_t)left ? wanted : (size_t)left, decoder->file);
    s->file_at = at + (long)*bytes;
    s->at += (long)*bytes;
    if (*bytes > 0u) {
        return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
    }
    return ferror(decoder->file) ? FLAC__STREAM_DECODER_READ_STATUS_ABORT
                                 : FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
}

static FLAC__StreamDecoderSeekStatus on_seek(const FLAC__StreamDecoder *flac, FLAC__uint64 offset,
                                             void *context) {
    (void)flac;
    FormatDecoder *decoder = context;
    FlacState *s = decoder->state;
    if (offset > (FLAC__uint64)shown_size(decoder, s)) {
        return FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;
    }
    s->at = (long)offset;
    return FLAC__STREAM_DECODER_SEEK_STATUS_OK;
}

static FLAC__StreamDecoderTellStatus on_tell(const FLAC__StreamDecoder *flac, FLAC__uint64 *offset,
                                             void *context) {
    (void)flac;
    const FormatDecoder *decoder = context;
    *offset = (FLAC__uint64)((const FlacState *)decoder->state)->at;
    return FLAC__STREAM_DECODER_TELL_STATUS_OK;
}

static FLAC__StreamDecoderLengthStatus on_length(const FLAC__StreamDecoder *flac, FLAC__uint64 *length,
                                                 void *context) {
    (void)flac;
    const FormatDecoder *decoder = context;
    *length = (FLAC__uint64)shown_size(decoder, decoder->state);
    return FLAC__STREAM_DECODER_LENGTH_STATUS_OK;
}

static FLAC__bool on_eof(const FLAC__StreamDecoder *flac, void *context) {
    (void)flac;
    const FormatDecoder *decoder = context;
    const FlacState *s = decoder->state;
    return s->at >= shown_size(decoder, s);
}

/* Find STREAMINFO, the seek table and the audio. */
static bool read_metadata(FormatDecoder *decoder, FlacState *s) {
    long at = decoder->audio_start + 4;
    bool last = false;
    memcpy(s->head, "fLaC", 4u);
    for (bool first = true; !last; first = false) {
        uint8_t header[4];
        if (fseek(decoder->file, at, SEEK_SET) != 0 || fread(header, 1u, 4u, decoder->file) != 4u) {
            return false;
        }
        long size = ((long)header[1] << 16) | ((long)header[2] << 8) | header[3];
        unsigned type = header[0] & 0x7Fu;
        last = (header[0] & 0x80u) != 0u;
        at += 4;
        if (size > decoder->file_size - at) {
            return false;
        }
        if (first) {
            if (type != FLAC__METADATA_TYPE_STREAMINFO || size != (long)STREAMINFO_BYTES ||
                fread(s->head + 8, 1u, STREAMINFO_BYTES, decoder->file) != STREAMINFO_BYTES) {
                return false;
            }
            memcpy(s->head + 4, "\x80\0\0\x22", 4u); /* the last block, unless... */
            s->head_size = 4 + 4 + (long)STREAMINFO_BYTES;
        } else if (type == FLAC__METADATA_TYPE_SEEKTABLE && s->table_size == 0 && size > 0 &&
                   size <= MAX_SEEK_BYTES && size % 18 == 0) {
            s->table_at = at;
            s->table_size = size;
            s->head[4] = 0u;
            memcpy(s->head + s->head_size, header, 4u);
            s->head[s->head_size] = 0x80u | FLAC__METADATA_TYPE_SEEKTABLE;
            s->head_size += 4;
        }
        at += size;
    }
    s->audio_at = at;
    s->file_at = -1;
    return true;
}

/* --- Audio -------------------------------------------------------------- */

static FLAC__StreamDecoderWriteStatus on_write(const FLAC__StreamDecoder *flac, const FLAC__Frame *frame,
                                               const FLAC__int32 *const buffer[], void *context) {
    (void)flac;
    FormatDecoder *decoder = context;
    FlacState *s = decoder->state;
    uint32_t bits = frame->header.bits_per_sample;
    if (frame->header.channels != decoder->channels || bits < 4u || bits > 32u) {
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }
    s->silence += s->block_frames; /* only the last block of a call is real */
    s->block_at = 0u;
    s->block_frames = frame->header.blocksize;
    s->scale = 1.0f / (float)(1u << (bits - 1u));
    for (uint32_t c = 0u; c < decoder->channels; ++c) {
        s->block[c] = buffer[c];
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

/* Nothing to do: the library goes on with the next good frame. */
static void on_error(const FLAC__StreamDecoder *flac, FLAC__StreamDecoderErrorStatus status,
                     void *context) {
    (void)flac;
    (void)status;
    (void)context;
}

/* Decode until there is something to play, or nothing more. */
static void next_block(FormatDecoder *decoder) {
    FlacState *s = decoder->state;
    s->block_at = s->block_frames = 0u;
    while (s->block_frames == 0u && s->silence == 0u && !s->ended) {
        if (!FLAC__stream_decoder_process_single(s->flac)) {
            /* Out of memory, or the card is gone. The block, if any, may be too. */
            s->block_frames = 0u;
            s->ended = true;
            decoder->last_error =
                FLAC__stream_decoder_get_state(s->flac) == FLAC__STREAM_DECODER_MEMORY_ALLOCATION_ERROR
                    ? FD_ERROR_MEMORY : FD_ERROR_DECODE;
        } else if (FLAC__stream_decoder_get_state(s->flac) == FLAC__STREAM_DECODER_END_OF_STREAM) {
            s->ended = true;
        }
    }
}

static bool flac_open(FormatDecoder *decoder) {
    FlacState *s = decoder->state = calloc(1u, sizeof(*s));
    if (!s) {
        return decoder_fail(decoder, FD_ERROR_MEMORY);
    }
    if (!read_metadata(decoder, s)) {
        return false;
    }
    const uint8_t *info = s->head + 8;
    decoder->source_rate = ((uint32_t)info[10] << 12) | ((uint32_t)info[11] << 4) | (info[12] >> 4);
    decoder->channels = ((info[12] >> 1) & 7u) + 1u;
    decoder->source_length = ((uint64_t)(info[13] & 0x0Fu) << 32) | ((uint32_t)info[14] << 24) |
                             ((uint32_t)info[15] << 16) | ((uint32_t)info[16] << 8) | info[17];

    s->flac = FLAC__stream_decoder_new();
    if (!s->flac ||
        FLAC__stream_decoder_init_stream(s->flac, on_read, on_seek, on_tell, on_length, on_eof,
                                         on_write, NULL, on_error, decoder) !=
            FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        return decoder_fail(decoder, FD_ERROR_MEMORY);
    }
    if (!FLAC__stream_decoder_process_until_end_of_metadata(s->flac)) {
        return false;
    }
    /* STREAMINFO can survive a truncated file. Only accept a decoder that
     * can produce something on its first read, even under Repeat One. */
    next_block(decoder);
    return decoder->last_error == FD_ERROR_NONE && (s->block_frames || s->silence);
}

static size_t flac_read(FormatDecoder *decoder, float *out, size_t frames) {
    FlacState *s = decoder->state;
    const uint32_t channels = decoder->channels;

    for (;;) {
        if (s->silence > 0u) {
            size_t count = frames < s->silence ? frames : s->silence;
            memset(out, 0, count * channels * sizeof(float));
            s->silence -= count;
            return count;
        }
        size_t count = s->block_frames - s->block_at;
        if (count > 0u) {
            count = count < frames ? count : frames;
            const float scale = s->scale;
            for (uint32_t c = 0u; c < channels; ++c) {
                const FLAC__int32 *in = s->block[c] + s->block_at;
                float *to = out + c;
                for (size_t i = 0u; i < count; ++i, to += channels) {
                    *to = (float)in[i] * scale;
                }
            }
            s->block_at += count;
            return count;
        }
        if (s->ended) {
            return 0u;
        }
        next_block(decoder);
    }
}

static bool flac_seek(FormatDecoder *decoder, uint64_t frame) {
    FlacState *s = decoder->state;
    s->block_at = s->block_frames = s->silence = 0u;
    s->ended = false;
    if (FLAC__stream_decoder_seek_absolute(s->flac, frame)) {
        return true;
    }
    /* Leave the decoder usable: it goes on from where it got to. */
    s->block_frames = s->silence = 0u;
    (void)FLAC__stream_decoder_flush(s->flac);
    return false;
}

static void flac_close(FormatDecoder *decoder) {
    FlacState *s = decoder->state;
    if (s && s->flac) {
        FLAC__stream_decoder_delete(s->flac);
    }
    free(s);
}

const DecoderBackend FlacBackend = {
    .open = flac_open,
    .read = flac_read,
    .seek = flac_seek,
    .close = flac_close,
};
