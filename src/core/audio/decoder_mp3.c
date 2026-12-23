/* MPEG audio through minimp3. */
#include "core/audio/decoder_private.h"
#include "core/audio/mp3_frame.h"

#define MINIMP3_FLOAT_OUTPUT
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"

#include <stdlib.h>
#include <string.h>

#define INPUT_BYTES 8192u
#define LOW_WATER   (MP3_MAX_FRAME_BYTES + 4u) /* a frame and the header after it */

/*
 * "Raw" samples count everything that comes out of the decoder, starting at the
 * first frame with audio. If the encoder noted how much silence it added, the
 * music is the part of them from `from` to `to`.
 */
typedef struct {
    mp3dec_t mp3;
    Mp3Layout layout;

    uint8_t input[INPUT_BYTES];
    size_t input_at, input_end;
    long file_at;       /* file offset of input_end */
    bool lost;          /* looking for a frame */

    uint64_t frame;     /* number of the next MPEG frame */
    bool exact;         /* ...is certain, not an estimate */
    bool flushed;

    uint64_t from, to;
    uint64_t target;    /* raw sample that a seek went for */
    float pcm[MINIMP3_MAX_SAMPLES_PER_FRAME];
    size_t pcm_at, pcm_end; /* sample frames */
} Mp3State;

/* Top the input up. A frame nearly always straddles two reads. */
static void refill(FormatDecoder *decoder, Mp3State *s) {
    size_t left = s->input_end - s->input_at;
    if (left >= LOW_WATER || s->file_at >= s->layout.end) {
        return;
    }
    memmove(s->input, s->input + s->input_at, left);
    size_t wanted = INPUT_BYTES - left;
    if ((long)wanted > s->layout.end - s->file_at) {
        wanted = (size_t)(s->layout.end - s->file_at);
    }
    size_t got = fread(s->input + left, 1u, wanted, decoder->file);
    s->input_at = 0u;
    s->input_end = left + got;
    s->file_at += (long)got;
    if (got < wanted) {
        s->layout.end = s->file_at; /* cut short, or the card is gone */
    }
}

static bool jump(FormatDecoder *decoder, Mp3State *s, long offset) {
    s->input_at = s->input_end = 0u;
    s->file_at = offset;
    return fseek(decoder->file, offset, SEEK_SET) == 0;
}

/* A frame of this stream that is complete, at `at` in the input. */
static bool frame_at(const Mp3State *s, size_t at, Mp3Frame *frame) {
    return at + 4u <= s->input_end && Mp3Frame_Parse(s->input + at, frame) &&
           Mp3Frame_SameStream(s->input + at, s->layout.header) && at + frame->bytes <= s->input_end;
}

/* The same, with another one behind it, if there is anything behind it. */
static bool frames_at(const Mp3State *s, size_t at, Mp3Frame *frame) {
    Mp3Frame next;
    return frame_at(s, at, frame) &&
           (at + frame->bytes + 4u > s->input_end ||
            (Mp3Frame_Parse(s->input + at + frame->bytes, &next) &&
             Mp3Frame_SameStream(s->input + at + frame->bytes, s->layout.header)));
}

/* Move to the next frame, over whatever does not belong there. */
static bool find_frame(FormatDecoder *decoder, Mp3State *s, Mp3Frame *frame) {
    for (;; ++s->input_at) {
        refill(decoder, s);
        if (s->input_at + 4u > s->input_end) {
            return false;
        }
        if (s->lost ? frames_at(s, s->input_at, frame) : frame_at(s, s->input_at, frame)) {
            s->lost = false;
            return true;
        }
        s->lost = true;
        s->exact = false;
    }
}

/* Decode one MPEG frame into pcm. A frame that cannot be decoded, because it is
 * damaged or needs data from before a seek, still takes its time. */
static void decode(FormatDecoder *decoder, Mp3State *s, const uint8_t *data, const Mp3Frame *frame) {
    mp3dec_frame_info_t info;
    int got = mp3dec_decode_frame(&s->mp3, data, (int)frame->bytes, s->pcm, &info);
    if (got <= 0) {
        memset(s->pcm, 0, sizeof(s->pcm));
    } else if (frame->channels < decoder->channels) {
        for (size_t i = frame->samples; i-- > 0u;) {
            s->pcm[2u * i] = s->pcm[2u * i + 1u] = s->pcm[i];
        }
    } else if (frame->channels > decoder->channels) {
        for (size_t i = 0u; i < frame->samples; ++i) {
            s->pcm[i] = 0.5f * (s->pcm[2u * i] + s->pcm[2u * i + 1u]);
        }
    }
    s->frame++;
}

/* The end of the music can still be inside the decoder when the file ends. Push
 * it out with a frame of silence. */
static bool flush(FormatDecoder *decoder, Mp3State *s) {
    const Mp3Layout *layout = &s->layout;
    if (s->flushed || !layout->has_delay || !layout->counted ||
        s->frame * layout->frame.samples >= s->to) {
        return false;
    }
    Mp3Frame frame;
    s->flushed = true;
    memset(s->input, 0, MP3_MAX_FRAME_BYTES);
    memcpy(s->input, layout->header, 4u);
    s->input[1] |= 1u; /* no checksum */
    s->input_at = s->input_end = 0u;
    if (!Mp3Frame_Parse(s->input, &frame)) {
        return false;
    }
    decode(decoder, s, s->input, &frame);
    return true;
}

/* After an estimated jump the frame number is off by a little. Once the end of
 * the file is in memory the remaining frames can be counted, and the music ends
 * where it should. */
static void count_remaining(Mp3State *s) {
    if (s->exact || s->lost || !s->layout.counted || s->file_at < s->layout.end) {
        return;
    }
    Mp3Frame frame;
    uint64_t left = 0u;
    for (size_t at = s->input_at; frame_at(s, at, &frame); at += frame.bytes) {
        left++;
    }
    if (left <= s->layout.frames) {
        s->frame = s->layout.frames - left;
        s->exact = true;
    }
}

/* Get the next frame that holds any music. */
static bool next_block(FormatDecoder *decoder, Mp3State *s) {
    const uint32_t samples = s->layout.frame.samples;
    for (;;) {
        Mp3Frame frame;
        count_remaining(s);
        /* While the number is an estimate, do not stop early because of it. */
        const uint64_t to = s->exact ? s->to : UINT64_MAX;
        if (s->frame * samples >= to) {
            return false;
        }
        if (find_frame(decoder, s, &frame)) {
            decode(decoder, s, s->input + s->input_at, &frame);
            s->input_at += frame.bytes;
        } else if (!flush(decoder, s)) {
            return false;
        }
        uint64_t start = (s->frame - 1u) * samples, end = start + samples;
        uint64_t first = s->from > s->target ? s->from : s->target;
        if (first < end) {
            s->pcm_at = first > start ? (size_t)(first - start) : 0u;
            s->pcm_end = (size_t)((end < to ? end : to) - start);
            return s->pcm_at < s->pcm_end;
        }
    }
}

static bool mp3_open(FormatDecoder *decoder) {
    Mp3State *s = decoder->state = calloc(1u, sizeof(*s));
    if (!s) {
        return decoder_fail(decoder, FD_ERROR_MEMORY);
    }
    Mp3Layout *layout = &s->layout;
    if (!Mp3Layout_Read(decoder->file, decoder->audio_start, decoder->file_size, layout)) {
        return false;
    }
    decoder->channels = layout->frame.channels;
    decoder->source_rate = layout->frame.rate;
    decoder->source_length = Mp3Layout_Length(layout);
    decoder->format_info.offset = (size_t)layout->first;
    decoder->format_info.has_vbr = !layout->constant;
    s->to = UINT64_MAX;
    if (layout->has_delay) {
        s->from = layout->delay + MP3_DECODER_DELAY;
        s->to = layout->counted ? s->from + decoder->source_length : UINT64_MAX;
    }
    s->exact = true;
    mp3dec_init(&s->mp3);
    return jump(decoder, s, layout->first) && next_block(decoder, s);
}

static size_t mp3_read(FormatDecoder *decoder, float *out, size_t frames) {
    Mp3State *s = decoder->state;
    if (s->pcm_at >= s->pcm_end && !next_block(decoder, s)) {
        return 0u;
    }
    size_t count = s->pcm_end - s->pcm_at;
    count = count < frames ? count : frames;
    memcpy(out, s->pcm + s->pcm_at * decoder->channels, count * decoder->channels * sizeof(float));
    s->pcm_at += count;
    return count;
}

/* How many frames to start early, so that the decoder is in the same state as if
 * it had come all the way: enough of them to fill the bit reservoir that frames
 * borrow from, and one for the overlap. */
static uint32_t warm_up(const Mp3Layout *layout) {
    const Mp3Frame *frame = &layout->frame;
    if (!(layout->header[1] & 2u) || (layout->header[1] & 4u)) {
        return 1u; /* Layer I or II */
    }
    uint32_t reservoir = (layout->header[1] & 8u) ? 511u : 255u;
    uint32_t main_data = frame->bytes > frame->side_end + 3u ? frame->bytes - frame->side_end - 3u : 1u;
    uint32_t frames = 2u + (reservoir + main_data - 1u) / main_data;
    return layout->constant ? frames : (frames > 10u ? frames : 10u);
}

/* VBRI: the size of every few frames, so this is exact, as long as the sizes
 * are not rounded. Moves `frame` back to the start of an entry. */
static long look_up(FormatDecoder *decoder, const Mp3Layout *layout, uint64_t *frame) {
    uint32_t wanted = (uint32_t)(*frame / layout->vbri_entry_frames);
    wanted = wanted < layout->vbri_entries ? wanted : layout->vbri_entries;
    uint64_t offset = 0u, total = 0u;
    if (fseek(decoder->file, layout->vbri_table, SEEK_SET) != 0) {
        return layout->end;
    }
    for (uint32_t entry = 0u; entry < layout->vbri_entries; ++entry) {
        uint32_t value = 0u;
        for (unsigned i = 0u; i < layout->vbri_entry_bytes; ++i) {
            int c = fgetc(decoder->file);
            value = (value << 8) | (c == EOF ? 0u : (uint8_t)c);
        }
        total += (uint64_t)value * layout->vbri_scale;
        if (entry + 1u == wanted) {
            offset = total;
        }
    }
    *frame = (uint64_t)wanted * layout->vbri_entry_frames;
    /* Does the first entry include the frame with the table? */
    long start = layout->first;
    if (wanted > 0u && total > (uint64_t)(layout->end - layout->first)) {
        start = layout->toc_start;
    }
    uint64_t most = (uint64_t)(layout->end - start);
    return start + (long)(offset < most ? offset : most);
}

/* Where MPEG frame `frame` is, by the encoder's table or by proportion. */
static long estimate(const Mp3Layout *layout, uint64_t frame) {
    if (layout->has_toc && layout->toc_bytes > 0u) {
        uint64_t place = (frame * 100u << 16) / layout->frames; /* 1/65536 of a percent */
        uint32_t percent = (uint32_t)(place >> 16);
        if (percent < 100u) {
            uint32_t low = layout->toc[percent];
            uint32_t high = percent < 99u ? layout->toc[percent + 1u] : 256u;
            high = high < low ? low : high;
            uint64_t part = ((uint64_t)low << 16) + (uint64_t)(high - low) * (place & 0xFFFFu);
            return layout->toc_start + (long)((part * layout->toc_bytes) >> 24);
        }
    }
    uint64_t audio = (uint64_t)(layout->end - layout->first);
    return layout->first + (long)(frame < layout->frames ? audio * frame / layout->frames : audio);
}

/* Go to `offset`. False unless a frame starts there, or up to 3 bytes later. */
static bool jump_to_frame(FormatDecoder *decoder, Mp3State *s, long offset) {
    if (offset >= s->layout.end || !jump(decoder, s, offset)) {
        return false;
    }
    refill(decoder, s);
    for (size_t i = 0u; i < 4u; ++i) {
        Mp3Frame found;
        if (frames_at(s, i, &found)) {
            s->input_at = i;
            return true;
        }
    }
    return false;
}

static bool mp3_seek(FormatDecoder *decoder, uint64_t position) {
    Mp3State *s = decoder->state;
    const Mp3Layout *layout = &s->layout;
    uint64_t raw = position + s->from;
    uint64_t frame = raw / layout->frame.samples;
    uint32_t early = warm_up(layout);
    frame = frame > early ? frame - early : 0u;

    mp3dec_init(&s->mp3);
    s->pcm_at = s->pcm_end = 0u;
    s->lost = s->flushed = false;
    s->target = raw;
    s->frame = frame;
    s->exact = true;
    if (frame == 0u) {
        return jump(decoder, s, layout->first);
    }

    long offset;
    if (layout->constant) {
        /* Padding makes frames differ by a byte; where exactly the encoder put
         * it is up to the encoder. */
        offset = layout->first + (long)(frame * layout->average_num / layout->average_den) - 1;
        if (jump_to_frame(decoder, s, offset)) {
            return true;
        }
    }
    if (layout->vbri_table) {
        offset = look_up(decoder, layout, &s->frame);
        if (layout->vbri_scale == 1u && jump_to_frame(decoder, s, offset)) {
            return true;
        }
    } else {
        offset = estimate(layout, frame);
    }
    offset = offset < layout->first ? layout->first : offset;
    s->lost = true;
    s->exact = false;
    return jump(decoder, s, offset < layout->end ? offset : layout->end);
}

static void mp3_close(FormatDecoder *decoder) {
    free(decoder->state);
}

const DecoderBackend Mp3Backend = {
    .open = mp3_open,
    .read = mp3_read,
    .seek = mp3_seek,
    .close = mp3_close,
};
