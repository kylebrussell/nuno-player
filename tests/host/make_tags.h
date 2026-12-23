/* ID3v2 tags for the tests. */
#ifndef MAKE_TAGS_H
#define MAKE_TAGS_H

#include "make_audio.h"

typedef struct {
    int version;       /* 2, 3 or 4 */
    bool unsync;       /* all of it */
    bool extended;     /* with an extended header */
    Bytes frames;
} Id3;

static inline void put_syncsafe(Bytes *out, uint32_t value) {
    put_be(out, (value >> 21 & 0x7Fu) << 24 | (value >> 14 & 0x7Fu) << 16 | (value >> 7 & 0x7Fu) << 8 | (value & 0x7Fu), 4u);
}

static inline void put_unsync(Bytes *out, const uint8_t *data, size_t size) {
    for (size_t i = 0u; i < size; ++i) {
        put(out, data + i, 1u);
        if (data[i] == 0xFFu) {
            put_be(out, 0u, 1u);
        }
    }
}

/* `id` as in version 2.3. For version 2.4, `flags` can ask for unsynchronisation
 * (2) and a data length indicator (1) in the frame. */
static inline void put_frame(Id3 *tag, const char *id, unsigned flags, const void *data, size_t size) {
    static const struct { char v2[4], v3[5]; } names[] = {
        { "TT2", "TIT2" }, { "TCO", "TCON" }, { "TCM", "TCOM" }, { "TXX", "TXXX" }, { "COM", "COMM" },
        { "PIC", "APIC" },
    };
    Bytes *out = &tag->frames, body = {0};
    if (flags & 1u) {
        put_syncsafe(&body, (uint32_t)size);
    }
    if (flags & 2u) {
        put_unsync(&body, data, size);
    } else {
        put(&body, data, size);
    }
    if (tag->version == 2) {
        for (size_t i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
            if (strcmp(id, names[i].v3) == 0) {
                put_text(out, names[i].v2);
            }
        }
        put_be(out, body.size, 3u);
    } else {
        put_text(out, id);
        if (tag->version == 4) {
            put_syncsafe(out, (uint32_t)body.size);
        } else {
            put_be(out, body.size, 4u);
        }
        put_be(out, flags, 2u);
    }
    put(out, body.data, body.size);
    free(body.data);
}

/* Latin-1 text; `name` for frames that have one. */
static inline void put_text_frame(Id3 *tag, const char *id, const char *name, const char *text) {
    Bytes body = {0};
    put_be(&body, 0u, 1u);
    if (strcmp(id, "COMM") == 0) {
        put_text(&body, "eng");
    }
    if (name) {
        put(&body, name, strlen(name) + 1u);
    }
    put_text(&body, text);
    put_frame(tag, id, 0u, body.data, body.size);
    free(body.data);
}

static inline void put_picture_frame(Id3 *tag, unsigned type, unsigned encoding, unsigned flags,
                                     const uint8_t *data, size_t size) {
    Bytes body = {0};
    put_be(&body, encoding, 1u);
    if (tag->version == 2) {
        put_text(&body, "JPG");
    } else {
        put(&body, "image/jpeg", 11u);
    }
    put_be(&body, type, 1u);
    if (encoding == 1u) {
        put(&body, "\xFF\xFE" "c\0\0", 6u); /* "c" and the end, both 16 bits wide */
    } else {
        put(&body, "cover", 6u);
    }
    put(&body, data, size);
    put_frame(tag, "APIC", flags, body.data, body.size);
    free(body.data);
}

/* The whole tag. */
static inline void put_id3(Bytes *out, Id3 *tag) {
    Bytes inside = {0}, all = {0};
    if (tag->extended && tag->version == 3) {
        put_be(&inside, 6u, 4u); put_be(&inside, 0u, 6u);
    } else if (tag->extended && tag->version == 4) {
        put_be(&inside, 6u, 4u); put_be(&inside, 0x0100u, 2u);
    }
    put(&inside, tag->frames.data, tag->frames.size);
    put(&inside, (uint8_t[32]){0}, 32u); /* padding */
    if (tag->unsync) {
        put_unsync(&all, inside.data, inside.size);
    } else {
        put(&all, inside.data, inside.size);
    }
    put_text(out, "ID3");
    put_be(out, (unsigned)tag->version << 8, 2u);
    put_be(out, (tag->unsync ? 0x80u : 0u) | (tag->extended ? 0x40u : 0u), 1u);
    put_syncsafe(out, (uint32_t)all.size);
    put(out, all.data, all.size);
    free(inside.data);
    free(all.data);
    free(tag->frames.data);
    memset(&tag->frames, 0, sizeof(tag->frames));
}

/* Silence, 128 kbit/s at 44.1 kHz. */
static inline void put_silent_mp3(Bytes *out, unsigned frames) {
    const uint8_t frame[417] = { 0xFF, 0xFB, 0x90, 0x00 };
    for (unsigned i = 0u; i < frames; ++i) {
        put(out, frame, sizeof(frame));
    }
}

/* Something that is not altered by reading it as text, or by accident. */
static inline void make_picture(uint8_t *data, size_t size, uint8_t seed) {
    for (size_t i = 0u; i < size; ++i) {
        /* Many a 0xFF, and zeros behind some of them. */
        uint32_t mix = ((uint32_t)i + seed) * 0x9E3779B1u;
        data[i] = (mix >> 28) < 5u ? 0xFFu : (mix >> 28) < 8u ? 0u : (uint8_t)(mix >> 8);
    }
    memcpy(data, "\xFF\xD8\xFF\xE0", 4u);
}

#endif /* MAKE_TAGS_H */
