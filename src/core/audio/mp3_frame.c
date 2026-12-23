#include "core/audio/mp3_frame.h"

#include <stdlib.h>
#include <string.h>

#define SCAN_BYTES   8192u  /* read at once while looking for the first frame */
#define SEARCH_BYTES 131072 /* how much padding or junk to look past */

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint16_t be16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

bool Mp3Frame_Parse(const uint8_t *h, Mp3Frame *frame) {
    static const uint16_t kbps[2][3][16] = {
        { { 0, 32, 64, 96, 128, 160, 192, 224, 256, 288, 320, 352, 384, 416, 448 },
          { 0, 32, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320, 384 },
          { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 } },
        { { 0, 32, 48, 56, 64, 80, 96, 112, 128, 144, 160, 176, 192, 224, 256 },
          { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
          { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 } },
    };
    static const uint16_t rates[3] = { 44100, 48000, 32000 };

    unsigned version = (h[1] >> 3) & 3u; /* 3 = MPEG-1, 2 = MPEG-2, 0 = MPEG-2.5 */
    unsigned layer = 4u - ((h[1] >> 1) & 3u);
    unsigned rate = (h[2] >> 2) & 3u;
    if (h[0] != 0xFFu || (h[1] & 0xE0u) != 0xE0u || version == 1u || layer == 4u || rate == 3u) {
        return false;
    }
    bool half = (version != 3u);
    bool mono = (h[3] >> 6) == 3u;
    frame->bitrate = 1000u * kbps[half][layer - 1u][h[2] >> 4];
    if (frame->bitrate == 0u) {
        return false;
    }
    frame->rate = rates[rate] >> (version == 3u ? 0u : version == 2u ? 1u : 2u);
    frame->samples = (layer == 1u) ? 384u : (layer == 3u && half) ? 576u : 1152u;
    frame->padded = (h[2] & 2u) != 0u;
    frame->bytes = (layer == 1u)
        ? (12u * frame->bitrate / frame->rate + frame->padded) * 4u
        : frame->samples / 8u * frame->bitrate / frame->rate + frame->padded;
    frame->channels = mono ? 1u : 2u;
    frame->side_end = 4u + (half ? (mono ? 9u : 17u) : (mono ? 17u : 32u));
    return true;
}

bool Mp3Frame_SameStream(const uint8_t *a, const uint8_t *b) {
    return a[0] == b[0] && ((a[1] ^ b[1]) & 0xFEu) == 0u && ((a[2] ^ b[2]) & 0x0Cu) == 0u;
}

/* Tags that follow the audio: ID3v1, and APEv2 before it. */
static long audio_end(FILE *file, long start, long file_size) {
    uint8_t tag[32];
    long end = file_size;
    if (end - start >= 128 && fseek(file, end - 128, SEEK_SET) == 0 &&
        fread(tag, 1u, 3u, file) == 3u && memcmp(tag, "TAG", 3u) == 0) {
        end -= 128;
    }
    if (end - start >= 32 && fseek(file, end - 32, SEEK_SET) == 0 &&
        fread(tag, 1u, 32u, file) == 32u && memcmp(tag, "APETAGEX", 8u) == 0) {
        uint32_t size = ((uint32_t)tag[15] << 24) | ((uint32_t)tag[14] << 16) |
                        ((uint32_t)tag[13] << 8) | tag[12];
        size += (tag[23] & 0x80u) ? 32u : 0u; /* a header as well */
        if (size >= 32u && size < (uint32_t)(end - start)) {
            end -= (long)size;
        }
    }
    return end;
}

/* The first frame at or after `*at` that another one follows. */
static bool find_first(FILE *file, long *at, long end, uint8_t *data, size_t *length,
                       Mp3Frame *frame) {
    const long limit = *at + SEARCH_BYTES;
    while (*at < end && *at < limit) {
        long left = end - *at;
        size_t wanted = left < (long)SCAN_BYTES ? (size_t)left : SCAN_BYTES;
        if (fseek(file, *at, SEEK_SET) != 0) {
            return false;
        }
        *length = fread(data, 1u, wanted, file);
        size_t i = 0u;
        for (; i + 4u <= *length; ++i) {
            Mp3Frame next;
            if (data[i] != 0xFFu || !Mp3Frame_Parse(data + i, frame)) {
                continue;
            }
            size_t after = i + frame->bytes;
            if (after + 4u > *length) {
                if ((long)*length < left && i > 0u) {
                    break; /* look again with this frame at the start */
                }
                if (after > *length) {
                    continue; /* cut short, or not a frame at all */
                }
            } else if (!Mp3Frame_Parse(data + after, &next) ||
                       !Mp3Frame_SameStream(data + i, data + after)) {
                continue; /* looked like a frame, but is not */
            }
            if (i > 0u) { /* have as many frames as possible in memory */
                *at += (long)i;
                left = end - *at;
                wanted = left < (long)SCAN_BYTES ? (size_t)left : SCAN_BYTES;
                if (fseek(file, *at, SEEK_SET) != 0) {
                    return false;
                }
                *length = fread(data, 1u, wanted, file);
            }
            return *length >= 4u;
        }
        if (i == 0u) {
            return false;
        }
        *at += (long)i;
    }
    return false;
}

/* Reads the encoder's notes, if the first frame holds them instead of audio. */
static bool read_info(const uint8_t *data, size_t length, Mp3Layout *layout, long at) {
    const Mp3Frame *frame = &layout->frame;
    size_t size = frame->bytes < length ? frame->bytes : length;
    size_t i = frame->side_end;

    if (i + 8u <= size && (memcmp(data + i, "Xing", 4u) == 0 || memcmp(data + i, "Info", 4u) == 0)) {
        uint32_t flags = be32(data + i + 4u);
        layout->constant = (data[i] == 'I');
        i += 8u;
        if ((flags & 1u) && i + 4u <= size) {
            layout->frames = be32(data + i);
            layout->counted = layout->frames > 0u;
            i += 4u;
        }
        if ((flags & 2u) && i + 4u <= size) {
            layout->toc_bytes = be32(data + i);
            i += 4u;
        }
        if ((flags & 4u) && i + 100u <= size) {
            memcpy(layout->toc, data + i, 100u);
            layout->has_toc = true;
            i += 100u;
        }
        i += (flags & 8u) ? 4u : 0u;
        layout->toc_start = at;
        /* LAME's extension, which others write too: a name, then settings. */
        if (i + 24u <= size && data[i] >= 0x20u && data[i] < 0x7Fu) {
            layout->delay = ((uint32_t)data[i + 21u] << 4) | (data[i + 22u] >> 4);
            layout->padding = ((uint32_t)(data[i + 22u] & 0x0Fu) << 8) | data[i + 23u];
            layout->has_delay = layout->counted && (layout->delay > 0u || layout->padding > 0u);
        }
        return true;
    }
    if (4u + 32u + 26u <= size && memcmp(data + 36u, "VBRI", 4u) == 0) {
        const uint8_t *vbri = data + 36u;
        layout->toc_start = at;
        layout->toc_bytes = be32(vbri + 10);
        layout->frames = be32(vbri + 14);
        layout->counted = layout->frames > 0u;
        layout->vbri_entries = be16(vbri + 18);
        layout->vbri_scale = be16(vbri + 20);
        layout->vbri_entry_bytes = be16(vbri + 22);
        layout->vbri_entry_frames = be16(vbri + 24);
        if (layout->vbri_entries > 0u && layout->vbri_entry_frames > 0u &&
            layout->vbri_entry_bytes >= 1u && layout->vbri_entry_bytes <= 4u) {
            layout->vbri_table = at + 36 + 26;
        }
        return true;
    }
    return false;
}

/* Look at the frames in memory: is the bit rate constant, and is padding used
 * to reach it exactly? Some encoders leave the padding out. */
static void measure(const uint8_t *data, size_t length, Mp3Layout *layout) {
    const Mp3Frame *first = &layout->frame;
    bool padded = false, same = true;
    Mp3Frame frame;
    for (size_t i = 0u; i + 4u <= length && Mp3Frame_Parse(data + i, &frame) &&
                        Mp3Frame_SameStream(data, data + i); i += frame.bytes) {
        padded |= frame.padded;
        same &= (frame.bitrate == first->bitrate);
    }
    layout->constant = same;
    layout->average_num = first->bytes - (first->padded ? (first->samples == 384u ? 4u : 1u) : 0u);
    layout->average_den = 1u;
    if (padded && first->samples != 384u) {
        layout->average_num = first->samples / 8u * first->bitrate;
        layout->average_den = first->rate;
    }
}

bool Mp3Layout_Read(FILE *file, long start, long file_size, Mp3Layout *layout) {
    memset(layout, 0, sizeof(*layout));
    uint8_t *data = malloc(SCAN_BYTES);
    if (!data) {
        return false;
    }
    layout->end = audio_end(file, start, file_size);

    long at = start;
    size_t length = 0u;
    bool found = find_first(file, &at, layout->end, data, &length, &layout->frame);
    if (found) {
        memcpy(layout->header, data, 4u);
        layout->first = at;
        bool constant = true;
        bool info = read_info(data, length, layout, at);
        if (info) {
            constant = layout->constant;
            size_t skip = layout->frame.bytes < length ? layout->frame.bytes : length;
            layout->first += (long)layout->frame.bytes;
            memmove(data, data + skip, length - skip);
            length -= skip;
            /* The frame with the notes can have a bit rate of its own. */
            Mp3Frame frame;
            if (length >= 4u && Mp3Frame_Parse(data, &frame) &&
                Mp3Frame_SameStream(layout->header, data)) {
                layout->frame = frame;
                memcpy(layout->header, data, 4u);
            }
        }
        measure(data, length, layout);
        layout->constant = layout->constant && constant;

        /* Do not believe notes about some other amount of audio: files get cut
         * short, or joined together. */
        uint64_t available = layout->end > layout->first ? (uint64_t)(layout->end - layout->first) : 0u;
        if (layout->counted && layout->toc_bytes > 0u) {
            uint64_t slack = layout->toc_bytes / 50u + 4096u;
            if (available + slack < layout->toc_bytes || available > layout->toc_bytes + slack) {
                layout->frames = layout->frames * available / layout->toc_bytes;
                layout->counted = false;
                layout->padding = 0u;
            }
        }
        if (layout->frames == 0u) {
            layout->frames = (available * layout->average_den + layout->average_num / 2u) /
                             layout->average_num;
        }
    }
    free(data);
    return found;
}

uint64_t Mp3Layout_Length(const Mp3Layout *layout) {
    uint64_t samples = layout->frames * layout->frame.samples;
    if (layout->has_delay) {
        uint64_t added = (uint64_t)layout->delay +
                         (layout->counted ? layout->padding : MP3_DECODER_DELAY);
        return samples > added ? samples - added : 0u;
    }
    return samples;
}
