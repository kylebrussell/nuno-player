/* M4A files: AAC and Apple Lossless. */
#include "core/audio/decoder_private.h"
#include "core/audio/m4a_codec.h"
#include "core/audio/mp4_file.h"

#include <stdlib.h>
#include <string.h>

/*
 * "Raw" frames count everything that the packets decode to. The music is the
 * part of them from `from` to `to`; the rest is what encoder and decoder need to
 * get going.
 */
typedef struct {
    Mp4File file;
    Mp4Packets packets;
    M4aCodec *codec;
    uint64_t from, to;
    uint64_t target;          /* raw frame that a seek went for */
    uint64_t next;            /* raw frame that the next packet starts with */
    size_t pcm_at, pcm_end;   /* frames left of the last one */
    bool silent;              /* it was damaged */
    size_t flushed;           /* delayed frames already drained at EOF */
} M4aState;

typedef enum { PACKET_GOOD, PACKET_BAD, PACKET_NONE } PacketResult;

static PacketResult read_packet(FormatDecoder *decoder, M4aState *s, size_t *size) {
    long at;
    uint32_t bytes;
    if (!Mp4Packets_Next(&s->packets, &at, &bytes) || at >= decoder->file_size) {
        return PACKET_NONE;
    }
    if (bytes == 0u || bytes > s->codec->input_room) {
        return PACKET_BAD;
    }
    /* The tables come through the same file. */
    if (ftell(decoder->file) != at && fseek(decoder->file, at, SEEK_SET) != 0) {
        return PACKET_NONE;
    }
    *size = fread(s->codec->input, 1u, bytes, decoder->file);
    return *size == bytes ? PACKET_GOOD : PACKET_NONE;
}

/* Get the next packet that holds any music. */
static bool next_packet(FormatDecoder *decoder, M4aState *s) {
    M4aCodec *codec = s->codec;
    while (s->next < s->to) {
        size_t size = 0u, frames = codec->packet_frames;
        PacketResult result = s->flushed ? PACKET_NONE : read_packet(decoder, s, &size);
        if (result == PACKET_NONE) {
            /* HE-AAC can retain more than a packet. Bound the drain even
             * if the file ends early and the codec keeps giving us silence. */
            if (s->flushed >= codec->delay) {
                return false;
            }
            frames = codec->decode(codec, 0u);
            if (!frames) {
                return false;
            }
            if (frames > codec->delay - s->flushed) {
                frames = codec->delay - s->flushed;
            }
            s->flushed += frames;
            s->silent = false;
        } else {
            size_t got = result == PACKET_GOOD ? codec->decode(codec, size) : 0u;
            s->silent = (got == 0u);
            frames = got > 0u ? got : frames;
        }
        const uint64_t start = s->next, end = start + frames;
        const uint64_t first = s->from > s->target ? s->from : s->target;
        s->next = end;
        if (first < end) {
            s->pcm_at = first > start ? (size_t)(first - start) : 0u;
            s->pcm_end = (size_t)((end < s->to ? end : s->to) - start);
            return s->pcm_at < s->pcm_end;
        }
    }
    return false;
}

/* What the file calls time, in frames. */
static uint64_t to_frames(const M4aState *s, uint64_t time) {
    return s->file.timescale == s->codec->rate ? time : time * s->codec->rate / s->file.timescale;
}

static bool m4a_open(FormatDecoder *decoder) {
    M4aState *s = decoder->state = calloc(1u, sizeof(*s));
    if (!s) {
        return decoder_fail(decoder, FD_ERROR_MEMORY);
    }
    Mp4File *file = &s->file;
    if (!Mp4File_Read(decoder->file, decoder->audio_start, decoder->file_size, file) ||
        (file->codec != MP4_AAC && file->codec != MP4_ALAC)) {
        return false; /* protected files end up here too */
    }
    const bool alac = (file->codec == MP4_ALAC);
    s->codec = alac ? AlacCodec_Open(file->config) : AacCodec_Open(file->config, file->config_size);
    if (!s->codec) {
        return false;
    }
    M4aCodec *codec = s->codec;
    Mp4Packets_Start(&s->packets, file);
    if (!alac) {
        size_t size;
        if (read_packet(decoder, s, &size) != PACKET_GOOD || !AacCodec_Probe(codec, size) ||
            !Mp4Packets_Seek(&s->packets, 0u)) {
            return false;
        }
    }
    decoder->format_info.format_type = alac ? AUDIO_FORMAT_ALAC : AUDIO_FORMAT_AAC;
    decoder->channels = codec->channels;
    decoder->source_rate = codec->rate;

    const uint64_t all = (uint64_t)file->packets * codec->packet_frames;
    /* Only the encoder trim belongs to the packet timeline. For a short
     * clip the first playable sample can be in the decoder's flush. */
    uint64_t trim = to_frames(s, file->delay);
    uint64_t length = to_frames(s, file->length);
    if (trim >= all) {
        trim = 0u;
    }
    if (length == 0u || length > all - trim) {
        length = all - trim;
    }
    s->from = trim + codec->delay;
    s->to = s->from + length;
    decoder->source_length = length;
    return next_packet(decoder, s);
}

static size_t m4a_read(FormatDecoder *decoder, float *out, size_t frames) {
    M4aState *s = decoder->state;
    if (s->pcm_at >= s->pcm_end && !next_packet(decoder, s)) {
        return 0u;
    }
    size_t count = s->pcm_end - s->pcm_at;
    count = count < frames ? count : frames;
    if (s->silent) {
        memset(out, 0, count * decoder->channels * sizeof(float));
    } else {
        s->codec->get(s->codec, s->pcm_at, out, count);
    }
    s->pcm_at += count;
    return count;
}

static bool m4a_seek(FormatDecoder *decoder, uint64_t frame) {
    M4aState *s = decoder->state;
    const M4aCodec *codec = s->codec;
    s->target = s->from + frame;
    /* Count warm-up packets from the input that contains the sample.
     * Its delayed output may be more than one packet later, even past EOF. */
    uint32_t packet = (uint32_t)((s->target - codec->delay) / codec->packet_frames);
    packet = packet > codec->warm_up + codec->intro ? packet - codec->warm_up : 0u;
    s->next = (uint64_t)packet * codec->packet_frames;
    s->pcm_at = s->pcm_end = 0u;
    s->flushed = 0u;
    codec->reset(s->codec);
    if (packet > 0u && codec->intro > 0u) {
        if (!Mp4Packets_Seek(&s->packets, 0u)) {
            return false;
        }
        for (uint32_t i = 0u; i < codec->intro; ++i) {
            size_t size;
            if (read_packet(decoder, s, &size) == PACKET_GOOD) {
                (void)codec->decode(s->codec, size);
            }
        }
    }
    return Mp4Packets_Seek(&s->packets, packet);
}

static void m4a_close(FormatDecoder *decoder) {
    M4aState *s = decoder->state;
    if (s && s->codec) {
        s->codec->close(s->codec);
    }
    free(s);
}

const DecoderBackend M4aBackend = {
    .open = m4a_open,
    .read = m4a_read,
    .seek = m4a_seek,
    .close = m4a_close,
};
