/* M4A files in every shape that turns up, around packets from m4a_packets.h or
 * uncompressed ALAC packets with the signal from numbered(). */
#ifndef MAKE_M4A_H
#define MAKE_M4A_H

#include "m4a_packets.h"
#include "make_audio.h"

typedef enum { M4A_ALAC, M4A_AAC, M4A_HE_AAC, M4A_HE_AAC_V2, M4A_PLAIN } M4aContent;

typedef struct {
    M4aContent content;
    unsigned frames; /* M4A_PLAIN length, or shorten the AAC-LC test tone */
    unsigned rate, bits, channels, packet_frames; /* M4A_PLAIN */
    /* How it is stored */
    bool moov_last;
    bool long_offsets;   /* co64, and an mdat with a 64-bit size */
    bool version_1;      /* 64-bit times */
    bool other_tracks;   /* chapters and a picture, before the audio */
    bool quicktime;      /* the codec's settings inside 'wave' */
    bool edit_list;      /* instead of iTunSMPB */
    bool omit_trim;      /* no iTunSMPB */
    unsigned movie_timescale;
    const char *sample_entry; /* instead of 'alac' or 'mp4a' */
    const Bytes *tags;   /* more contents for ilst */
} M4aOptions;

static inline size_t begin_box(Bytes *out, const char *type) {
    put_be(out, 0u, 4u);
    put(out, type, 4u);
    return out->size - 8u;
}

static inline void end_box(Bytes *out, size_t start) {
    size_t size = out->size - start;
    for (unsigned i = 0u; i < 4u; ++i) {
        out->data[start + i] = (uint8_t)(size >> (24u - 8u * i));
    }
}

static inline void put_time(Bytes *out, uint64_t value, bool wide) { put_be(out, value, wide ? 8u : 4u); }

/* An item of ilst. `name` is for items of type '----'. */
static inline void put_tag(Bytes *out, const char *type, const char *name, unsigned format,
                           const void *data, size_t size) {
    size_t item = begin_box(out, type);
    if (name) {
        size_t box = begin_box(out, "mean");
        put_be(out, 0u, 4u); put_text(out, "com.apple.iTunes");
        end_box(out, box);
        box = begin_box(out, "name");
        put_be(out, 0u, 4u); put_text(out, name);
        end_box(out, box);
    }
    size_t box = begin_box(out, "data");
    put_be(out, format, 4u); put_be(out, 0u, 4u);
    put(out, data, size);
    end_box(out, box);
    end_box(out, item);
}

/* How many packets are in chunk `n`: 3, 5, 5, 1, 3, 5, 5, 1 ... */
static inline unsigned chunk_packets(unsigned n) {
    static const unsigned counts[] = { 3u, 5u, 5u, 1u };
    return counts[n % 4u];
}

static inline void put_plain_packet(Bytes *out, const M4aOptions *o, unsigned first) {
    const unsigned frames = o->frames - first < o->packet_frames ? o->frames - first : o->packet_frames;
    uint8_t *data = calloc(1u, 16u + (size_t)frames * o->channels * 4u);
    BitWriter bits = { data, 0u };
    bool partial = frames < o->packet_frames;
    put_bits(&bits, o->channels == 2u ? 1u : 0u, 3u);
    put_bits(&bits, 0u, 16u);
    put_bits(&bits, partial, 1u);
    put_bits(&bits, 1u, 3u); /* not compressed */
    if (partial) {
        put_bits(&bits, frames, 32u);
    }
    for (unsigned i = 0u; i < frames * o->channels; ++i) {
        int32_t value = numbered(first + i / o->channels, i % o->channels);
        put_bits(&bits, (uint32_t)value >> (32u - o->bits), o->bits);
    }
    put_bits(&bits, 7u, 3u);
    put(out, data, (bits.bit + 7u) / 8u);
    free(data);
}

static inline void put_track_head(Bytes *out, const char *handler, unsigned timescale,
                                  uint64_t duration, bool wide) {
    size_t box = begin_box(out, "mdhd");
    put_be(out, wide ? 0x01000000u : 0u, 4u);
    put_time(out, 1u, wide); put_time(out, 2u, wide);
    put_be(out, timescale, 4u); put_time(out, duration, wide); put_be(out, 0u, 4u);
    end_box(out, box);
    box = begin_box(out, "hdlr");
    put_be(out, 0u, 8u); put_text(out, handler); put_be(out, 0u, 13u - 5u); put_be(out, 0u, 5u);
    end_box(out, box);
}

/* A track that has nothing to do with the audio. */
static inline void put_other_track(Bytes *out, const char *handler, const char *codec) {
    size_t trak = begin_box(out, "trak"), mdia = begin_box(out, "mdia");
    put_track_head(out, handler, 1000u, 5000u, false);
    size_t minf = begin_box(out, "minf"), stbl = begin_box(out, "stbl"), box = begin_box(out, "stsd");
    put_be(out, 1u, 8u); put_be(out, 36u, 4u); put(out, codec, 4u);
    put_be(out, 1u, 8u); put_be(out, 0u, 8u); put_be(out, 0u, 8u); put_be(out, 0u, 4u);
    end_box(out, box);
    box = begin_box(out, "stsz"); put_be(out, 0u, 8u); put_be(out, 1u, 4u); put_be(out, 9u, 4u); end_box(out, box);
    box = begin_box(out, "stsc"); put_be(out, 1u, 8u); put_be(out, 1u, 4u); put_be(out, 1u, 4u); put_be(out, 1u, 4u); end_box(out, box);
    box = begin_box(out, "stco"); put_be(out, 1u, 8u); put_be(out, 40u, 4u); end_box(out, box);
    end_box(out, stbl); end_box(out, minf); end_box(out, mdia); end_box(out, trak);
}

typedef struct {
    const char *codec;
    unsigned timescale, packet_ticks, delay, length;
    unsigned count, *sizes;
    Bytes config, data;
} M4aStream;

static inline void put_moov(Bytes *out, const M4aOptions *o, const M4aStream *s, uint64_t base) {
    const bool wide = o->version_1;
    const uint64_t all = (uint64_t)s->count * s->packet_ticks;
    const unsigned film = o->movie_timescale ? o->movie_timescale : s->timescale;
    size_t moov = begin_box(out, "moov"), box = begin_box(out, "mvhd");
    put_be(out, wide ? 0x01000000u : 0u, 4u);
    put_time(out, 1u, wide); put_time(out, 2u, wide); put_be(out, film, 4u);
    put_time(out, all * film / s->timescale, wide);
    for (unsigned i = 0u; i < 80u; ++i) {
        put_be(out, 0u, 1u);
    }
    end_box(out, box);
    if (o->other_tracks) {
        put_other_track(out, "text", "text");
        put_other_track(out, "vide", "jpeg");
    }

    size_t trak = begin_box(out, "trak");
    if (o->edit_list) {
        size_t edts = begin_box(out, "edts");
        box = begin_box(out, "elst");
        put_be(out, wide ? 0x01000000u : 0u, 4u); put_be(out, 2u, 4u);
        put_time(out, 0u, wide); put_time(out, UINT64_MAX, wide); put_be(out, 0x10000u, 4u); /* empty */
        put_time(out, ((uint64_t)s->length * film + s->timescale / 2u) / s->timescale, wide);
        put_time(out, s->delay, wide); put_be(out, 0x10000u, 4u);
        end_box(out, box);
        end_box(out, edts);
    }
    size_t mdia = begin_box(out, "mdia");
    put_track_head(out, "soun", s->timescale, all, wide);
    size_t minf = begin_box(out, "minf"), stbl = begin_box(out, "stbl");

    box = begin_box(out, "stsd");
    put_be(out, 1u, 8u);
    size_t entry = begin_box(out, o->sample_entry ? o->sample_entry : s->codec);
    put_be(out, 1u, 8u); put_be(out, o->quicktime ? 1u : 0u, 2u); put_be(out, 0u, 6u);
    put_be(out, 2u, 2u); put_be(out, 16u, 2u); put_be(out, 0u, 4u); put_be(out, 44100u, 2u); put_be(out, 0u, 2u);
    size_t wave = 0u;
    if (o->quicktime) {
        put_be(out, 0u, 8u); put_be(out, 0u, 8u);
        wave = begin_box(out, "wave");
        size_t frma = begin_box(out, "frma"); put_text(out, s->codec); end_box(out, frma);
    }
    if (s->codec[0] == 'a') {
        size_t inner = begin_box(out, "alac");
        put_be(out, 0u, 4u); put(out, s->config.data, s->config.size);
        end_box(out, inner);
    } else {
        size_t inner = begin_box(out, "esds");
        const unsigned size = (unsigned)s->config.size;
        put_be(out, 0u, 4u);
        put_be(out, 0x03u, 1u); put_be(out, 0x80808000u | (3u + 5u + 13u + 5u + size), 4u);
        put_be(out, 0u, 3u);
        put_be(out, 0x04u, 1u); put_be(out, 13u + 2u + size, 1u); /* sizes come short and long */
        put_be(out, 0x4015u, 2u); put_be(out, 0u, 3u); put_be(out, 0u, 8u);
        put_be(out, 0x05u, 1u); put_be(out, size, 1u);
        put(out, s->config.data, size);
        end_box(out, inner);
    }
    if (wave) {
        end_box(out, wave);
    }
    end_box(out, entry);
    end_box(out, box);

    box = begin_box(out, "stts");
    if (s->delay == 0u) { /* lossless files say how short the last packet is */
        put_be(out, 2u, 8u); put_be(out, s->count - 1u, 4u); put_be(out, s->packet_ticks, 4u);
        put_be(out, 1u, 4u); put_be(out, s->length - (s->count - 1u) * s->packet_ticks, 4u);
    } else {
        put_be(out, 1u, 8u); put_be(out, s->count, 4u); put_be(out, s->packet_ticks, 4u);
    }
    end_box(out, box);

    /* One entry in stsc for each change of the number of packets. */
    unsigned chunks = 0u, runs = 0u, before = 0u;
    for (unsigned n = 0u; n < s->count; n += chunk_packets(chunks++)) {
        runs += (chunk_packets(chunks) != before);
        before = chunk_packets(chunks);
    }
    box = begin_box(out, "stsc");
    put_be(out, runs, 8u);
    before = 0u;
    for (unsigned c = 0u; c < chunks; ++c) {
        if (chunk_packets(c) != before) {
            before = chunk_packets(c);
            put_be(out, c + 1u, 4u); put_be(out, before, 4u); put_be(out, 1u, 4u);
        }
    }
    end_box(out, box);

    bool same = s->count > 1u;
    for (unsigned n = 1u; n < s->count; ++n) {
        same &= s->sizes[n] == s->sizes[0];
    }
    box = begin_box(out, "stsz");
    put_be(out, 0u, 4u); put_be(out, same ? s->sizes[0] : 0u, 4u); put_be(out, s->count, 4u);
    for (unsigned n = 0u; !same && n < s->count; ++n) {
        put_be(out, s->sizes[n], 4u);
    }
    end_box(out, box);

    box = begin_box(out, o->long_offsets ? "co64" : "stco");
    put_be(out, chunks, 8u);
    for (unsigned c = 0u, n = 0u; c < chunks; ++c) {
        put_be(out, base, o->long_offsets ? 8u : 4u);
        for (unsigned i = 0u; i < chunk_packets(c) && n < s->count; ++i) {
            base += s->sizes[n++];
        }
        base += 7u; /* chunks need not follow one another */
    }
    end_box(out, box);
    end_box(out, stbl); end_box(out, minf); end_box(out, mdia); end_box(out, trak);

    size_t udta = begin_box(out, "udta"), meta = begin_box(out, "meta");
    if (!o->quicktime) {
        put_be(out, 0u, 4u);
    }
    box = begin_box(out, "hdlr"); put_be(out, 0u, 8u); put_text(out, "mdirappl"); put_be(out, 0u, 8u); put_be(out, 0u, 2u); end_box(out, box);
    size_t ilst = begin_box(out, "ilst");
    if (o->tags) {
        put(out, o->tags->data, o->tags->size);
    }
    if (!o->edit_list && !o->omit_trim) {
        char text[128];
        snprintf(text, sizeof(text), " 00000000 %08X %08X %016X 00000000 00000000", s->delay,
                 (unsigned)(all - s->delay - s->length), s->length);
        put_tag(out, "----", "iTunSMPB", 1u, text, strlen(text));
    }
    end_box(out, ilst); end_box(out, meta); end_box(out, udta);
    end_box(out, moov);
}

static inline void write_m4a_file(const char *path, const M4aOptions *o) {
    M4aStream s = { .codec = "mp4a" };
    const uint16_t *sizes = NULL;
    switch (o->content) {
        case M4A_ALAC:
            s = (M4aStream){ .codec = "alac", .timescale = 44100u, .packet_ticks = 4096u, .length = 10000u,
                             .count = sizeof(alac_sizes) / sizeof(alac_sizes[0]) };
            sizes = alac_sizes;
            put(&s.config, alac_config, sizeof(alac_config));
            put(&s.data, alac_data, sizeof(alac_data));
            break;
        case M4A_AAC:
            s = (M4aStream){ .codec = "mp4a", .timescale = 22050u, .packet_ticks = 1024u, .delay = 2112u,
                             .length = 8000u, .count = sizeof(aac_sizes) / sizeof(aac_sizes[0]) };
            if (o->frames && o->frames < s.length) {
                s.length = o->frames;
                s.count = (s.delay + s.length + s.packet_ticks - 1u) / s.packet_ticks;
            }
            sizes = aac_sizes;
            put(&s.config, aac_config, sizeof(aac_config));
            put(&s.data, aac_data, sizeof(aac_data));
            break;
        case M4A_HE_AAC: /* in units of half the rate it plays at */
            s = (M4aStream){ .codec = "mp4a", .timescale = 22050u, .packet_ticks = 1024u, .delay = 2112u,
                             .length = 10000u, .count = sizeof(he_aac_sizes) / sizeof(he_aac_sizes[0]) };
            sizes = he_aac_sizes;
            put(&s.config, he_aac_config, sizeof(he_aac_config));
            put(&s.data, he_aac_data, sizeof(he_aac_data));
            break;
        case M4A_HE_AAC_V2:
            s = (M4aStream){ .codec = "mp4a", .timescale = 22050u, .packet_ticks = 1024u, .delay = 2112u,
                             .length = 30000u, .count = sizeof(he_aac_v2_sizes) / sizeof(he_aac_v2_sizes[0]) };
            sizes = he_aac_v2_sizes;
            put(&s.config, he_aac_v2_config, sizeof(he_aac_v2_config));
            put(&s.data, he_aac_v2_data, sizeof(he_aac_v2_data));
            break;
        case M4A_PLAIN:
            s = (M4aStream){ .codec = "alac", .timescale = o->rate, .packet_ticks = o->packet_frames,
                             .length = o->frames,
                             .count = (o->frames + o->packet_frames - 1u) / o->packet_frames };
            put_be(&s.config, o->packet_frames, 4u); put_be(&s.config, o->bits, 2u);
            put_be(&s.config, 0x280A0Eu, 3u); put_be(&s.config, o->channels, 1u);
            put_be(&s.config, 255u, 2u); put_be(&s.config, 0u, 8u); put_be(&s.config, o->rate, 4u);
            break;
    }
    s.sizes = calloc(s.count, sizeof(unsigned));
    for (unsigned n = 0u; n < s.count; ++n) {
        size_t before = s.data.size;
        if (sizes) {
            s.sizes[n] = sizes[n];
        } else {
            put_plain_packet(&s.data, o, n * o->packet_frames);
            s.sizes[n] = (unsigned)(s.data.size - before);
        }
    }

    Bytes out = {0}, audio = {0};
    size_t box = begin_box(&out, "ftyp");
    put_text(&out, "M4A "); put_be(&out, 0u, 4u);
    end_box(&out, box);
    for (unsigned c = 0u, n = 0u, at = 0u; n < s.count; ++c) {
        for (unsigned i = 0u; i < chunk_packets(c) && n < s.count; ++i, ++n) {
            put(&audio, s.data.data + at, s.sizes[n]);
            at += s.sizes[n];
        }
        put(&audio, "\xFF\xFF\xFF\xFF\xFF\xFF\xFF", 7u);
    }
    const size_t mdat_head = o->long_offsets ? 16u : 8u;
    if (!o->moov_last) {
        Bytes sized = {0};
        put_moov(&sized, o, &s, 0u);
        put_moov(&out, o, &s, out.size + sized.size + mdat_head);
        free(sized.data);
    }
    const size_t base = out.size + mdat_head;
    put_be(&out, o->long_offsets ? 1u : audio.size + 8u, 4u);
    put_text(&out, "mdat");
    if (o->long_offsets) {
        put_be(&out, audio.size + 16u, 8u);
    }
    put(&out, audio.data, audio.size);
    if (o->moov_last) {
        put_moov(&out, o, &s, base);
    }
    save(path, &out);
    free(audio.data);
    free(s.data.data);
    free(s.config.data);
    free(s.sizes);
}

#endif /* MAKE_M4A_H */
