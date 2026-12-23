#include "nuno/track_tags.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

/* --- Text ------------------------------------------------------------- */

typedef struct {
    char *data;
    size_t size;
    size_t length;
} Text;

static void put_char(Text *text, char c) {
    bool blank = (text->length == 0u || text->data[text->length - 1u] == ' ');
    if ((c == ' ' && blank) || text->length + 1u >= text->size) {
        return;
    }
    text->data[text->length++] = c;
    text->data[text->length] = '\0';
}

static void put_string(Text *text, const char *string) {
    while (*string) {
        put_char(text, *string++);
    }
}

/* Reduce one Unicode character to the ASCII the 5x7 font has. */
static void put_unicode(Text *text, uint32_t c) {
    static const char latin1[] =
        "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    static const char latin_a[] =
        "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkk"
        "LlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs";
    _Static_assert(sizeof(latin1) == 64 + 1, "one entry per character");
    _Static_assert(sizeof(latin_a) == 128 + 1, "one entry per character");

    if (c < 0x20u || c == 0x7Fu || c == 0xA0u || (c >= 0x2000u && c <= 0x200Au) || c == 0x3000u) {
        put_char(text, ' ');
    } else if (c < 0x7Fu) {
        put_char(text, (char)c);
    } else if ((c >= 0x300u && c <= 0x36Fu) || (c >= 0x200Bu && c <= 0x200Fu) || c == 0xFEFFu) {
        /* Accents that macOS stores after the letter, and invisible marks. */
    } else if (c == 0xC6u || c == 0xE6u) {
        put_string(text, c == 0xC6u ? "AE" : "ae");
    } else if (c == 0xDFu) {
        put_string(text, "ss");
    } else if (c >= 0xC0u && c <= 0xFFu) {
        put_char(text, latin1[c - 0xC0u]);
    } else if (c == 0x152u || c == 0x153u) {
        put_string(text, c == 0x152u ? "OE" : "oe");
    } else if (c >= 0x100u && c <= 0x17Fu) {
        put_char(text, latin_a[c - 0x100u]);
    } else if (c >= 0x218u && c <= 0x21Bu) {
        put_char(text, "SsTt"[c - 0x218u]);
    } else if (c >= 0x2010u && c <= 0x2015u) {
        put_char(text, '-');
    } else if (c == 0xB4u || c == 0x2032u || (c >= 0x2018u && c <= 0x201Bu)) {
        put_char(text, '\'');
    } else if (c == 0xABu || c == 0xBBu || c == 0x2033u || (c >= 0x201Cu && c <= 0x201Fu)) {
        put_char(text, '"');
    } else if (c == 0x2026u) {
        put_string(text, "...");
    } else {
        put_char(text, '?');
    }
}

static void finish(Text *text) {
    while (text->length > 0u && text->data[text->length - 1u] == ' ') {
        text->data[--text->length] = '\0';
    }
}

static Text begin(char *out, size_t size) {
    out[0] = '\0';
    return (Text){ .data = out, .size = size };
}

static void from_utf8(char *out, size_t size, const uint8_t *data, size_t length) {
    Text text = begin(out, size);
    for (size_t i = 0u; i < length && data[i];) {
        uint32_t c = data[i++];
        unsigned more = (c >= 0xF0u && c < 0xF8u) ? 3u : (c >= 0xE0u && c < 0xF0u) ? 2u
                      : (c >= 0xC0u && c < 0xE0u) ? 1u : 0u;
        if (more > 0u) {
            c &= 0x3Fu >> more;
            for (; more > 0u && i < length && (data[i] & 0xC0u) == 0x80u; --more) {
                c = (c << 6) | (data[i++] & 0x3Fu);
            }
            if (more > 0u) {
                if (i >= length) {
                    break; /* cut off in the middle of a character */
                }
                c = 0xFFFDu;
            }
        } else if (c >= 0x80u) {
            c = 0xFFFDu;
        }
        put_unicode(&text, c);
    }
    finish(&text);
}

void TrackText_FromUtf8(char *out, size_t size, const char *utf8) {
    from_utf8(out, size, (const uint8_t *)utf8, strlen(utf8));
}

/* Files that say Latin-1 usually mean Windows-1252. */
static void from_latin1(char *out, size_t size, const uint8_t *data, size_t length) {
    static const uint16_t windows[32] = {
        [0x05] = 0x2026, [0x0A] = 0x160, [0x0C] = 0x152, [0x0E] = 0x17D,
        [0x11] = 0x2018, [0x12] = 0x2019, [0x13] = 0x201C, [0x14] = 0x201D,
        [0x16] = 0x2013, [0x17] = 0x2014, [0x1A] = 0x161, [0x1C] = 0x153,
        [0x1E] = 0x17E, [0x1F] = 0x178,
    };
    Text text = begin(out, size);
    for (size_t i = 0u; i < length && data[i]; ++i) {
        uint32_t c = data[i];
        if (c >= 0x80u && c < 0xA0u) {
            c = windows[c - 0x80u] ? windows[c - 0x80u] : 0xFFFDu;
        }
        put_unicode(&text, c);
    }
    finish(&text);
}

static void from_utf16(char *out, size_t size, const uint8_t *data, size_t length, bool big_endian) {
    if (length >= 2u && ((data[0] == 0xFFu && data[1] == 0xFEu) ||
                         (data[0] == 0xFEu && data[1] == 0xFFu))) {
        big_endian = (data[0] == 0xFEu);
        data += 2;
        length -= 2u;
    }
    Text text = begin(out, size);
    for (size_t i = 0u; i + 1u < length; i += 2u) {
        uint32_t c = big_endian ? (uint32_t)((data[i] << 8) | data[i + 1u])
                                : (uint32_t)((data[i + 1u] << 8) | data[i]);
        if (c == 0u) {
            break;
        }
        if (c >= 0xDC00u && c <= 0xDFFFu) {
            continue; /* second half of a pair; the first half drew the "?" */
        }
        put_unicode(&text, c);
    }
    finish(&text);
}

/* --- Fields shared by all tag formats --------------------------------- */

typedef enum {
    FIELD_NONE,
    FIELD_TITLE,
    FIELD_ARTIST,
    FIELD_ALBUM,
    FIELD_ALBUM_ARTIST,
    FIELD_TRACK,
    FIELD_DISC,
    FIELD_COMPILATION,
} Field;

/* The first value wins, so a file with several artists shows the main one. */
static void store(TrackTags *tags, Field field, const char *value) {
    char *text = NULL;
    switch (field) {
        case FIELD_TITLE:        text = tags->title; break;
        case FIELD_ARTIST:       text = tags->artist; break;
        case FIELD_ALBUM:        text = tags->album; break;
        case FIELD_ALBUM_ARTIST: text = tags->album_artist; break;
        case FIELD_TRACK:        tags->track = (uint16_t)strtoul(value, NULL, 10); break;
        case FIELD_DISC:         tags->disc = (uint16_t)strtoul(value, NULL, 10); break;
        case FIELD_COMPILATION:  tags->compilation = (value[0] == '1'); break;
        default: break;
    }
    if (text && text[0] == '\0') {
        strcpy(text, value); /* both are TRACK_TEXT_SIZE */
    }
}

static bool read_at(FILE *file, long offset, void *data, size_t size) {
    return offset >= 0 && fseek(file, offset, SEEK_SET) == 0 && fread(data, 1u, size, file) == size;
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t le32(const uint8_t *p) {
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static uint32_t syncsafe(const uint8_t *p) {
    return ((uint32_t)(p[0] & 0x7Fu) << 21) | ((uint32_t)(p[1] & 0x7Fu) << 14) |
           ((uint32_t)(p[2] & 0x7Fu) << 7) | (p[3] & 0x7Fu);
}

/* --- ID3v2 ------------------------------------------------------------ */

/* Older tags can be "unsynchronised" as a whole: a zero follows every 0xFF and
 * has to be taken out before anything, sizes included, makes sense. */
typedef struct {
    FILE *file;
    long at;
    long end;
    bool unsync;
    uint8_t previous;
} TagReader;

static size_t tag_read(TagReader *reader, uint8_t *data, size_t size) {
    size_t count = 0u;
    if (reader->at >= reader->end || fseek(reader->file, reader->at, SEEK_SET) != 0) {
        return 0u;
    }
    if (!reader->unsync) {
        size_t left = (size_t)(reader->end - reader->at);
        count = fread(data, 1u, size < left ? size : left, reader->file);
        reader->at += (long)count;
        return count;
    }
    while (count < size && reader->at < reader->end) {
        int c = fgetc(reader->file);
        if (c == EOF) {
            break;
        }
        reader->at++;
        if (!(reader->previous == 0xFFu && c == 0)) {
            data[count++] = (uint8_t)c;
        }
        reader->previous = (uint8_t)c;
    }
    return count;
}

static void tag_skip(TagReader *reader, uint32_t size) {
    if (!reader->unsync) {
        reader->at = (size < (uint32_t)(reader->end - reader->at)) ? reader->at + (long)size
                                                                   : reader->end;
        return;
    }
    uint8_t scratch[64];
    while (size > 0u) {
        size_t count = tag_read(reader, scratch, size < sizeof(scratch) ? size : sizeof(scratch));
        if (count == 0u) {
            return;
        }
        size -= (uint32_t)count;
    }
}

static bool is_frame_id(const uint8_t *id, size_t length) {
    for (size_t i = 0u; i < length; ++i) {
        if (!isupper(id[i]) && !isdigit(id[i])) {
            return false;
        }
    }
    return true;
}

/* Sizes in version 2.4 have seven bits to the byte, but iTunes long wrote
 * eight. Go by which of the two lands on another frame. */
static uint32_t frame_size_v4(TagReader *reader, const uint8_t *size) {
    uint32_t plain = be32(size), safe = syncsafe(size);
    if (plain == safe) {
        return safe;
    }
    if ((size[0] | size[1] | size[2] | size[3]) & 0x80u) {
        return plain;
    }
    long next = reader->at + (long)safe;
    uint8_t id[4];
    if (next == reader->end ||
        (next + 10 <= reader->end && read_at(reader->file, next, id, 4u) &&
         (is_frame_id(id, 4u) || be32(id) == 0u))) {
        return safe;
    }
    return plain;
}

static Field id3_field(const char *id, int version) {
    static const struct {
        char v2[4];
        char v3[5];
        Field field;
    } fields[] = {
        { "TT2", "TIT2", FIELD_TITLE },
        { "TP1", "TPE1", FIELD_ARTIST },
        { "TAL", "TALB", FIELD_ALBUM },
        { "TP2", "TPE2", FIELD_ALBUM_ARTIST },
        { "TRK", "TRCK", FIELD_TRACK },
        { "TPA", "TPOS", FIELD_DISC },
        { "TCP", "TCMP", FIELD_COMPILATION },
    };
    for (size_t i = 0u; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        if (strcmp(id, version == 2 ? fields[i].v2 : fields[i].v3) == 0) {
            return fields[i].field;
        }
    }
    return FIELD_NONE;
}

static size_t remove_unsync(uint8_t *data, size_t length) {
    size_t out = 0u;
    for (size_t i = 0u; i < length; ++i) {
        if (!(i > 0u && data[i] == 0u && data[i - 1u] == 0xFFu)) {
            data[out++] = data[i];
        }
    }
    return out;
}

static void store_id3_text(TrackTags *tags, Field field, const uint8_t *data, size_t length) {
    char value[TRACK_TEXT_SIZE];
    if (length < 2u) {
        return;
    }
    switch (data[0]) {
        case 0u: from_latin1(value, sizeof(value), data + 1, length - 1u); break;
        case 1u: from_utf16(value, sizeof(value), data + 1, length - 1u, false); break;
        case 2u: from_utf16(value, sizeof(value), data + 1, length - 1u, true); break;
        case 3u: from_utf8(value, sizeof(value), data + 1, length - 1u); break;
        default: return;
    }
    store(tags, field, value);
}

static void read_frames(TagReader *reader, int version, bool all_unsync, TrackTags *tags) {
    const size_t header_size = (version == 2) ? 6u : 10u;
    const size_t id_size = (version == 2) ? 3u : 4u;
    uint8_t header[10];

    while (tag_read(reader, header, header_size) == header_size && is_frame_id(header, id_size)) {
        char id[5] = {0};
        memcpy(id, header, id_size);

        uint32_t size;
        uint32_t extra = 0u; /* bytes between the header and the text */
        bool readable = true, unsync = false;
        if (version == 2) {
            size = ((uint32_t)header[3] << 16) | ((uint32_t)header[4] << 8) | header[5];
        } else if (version == 3) {
            size = be32(header + 4);
            readable = (header[9] & 0xC0u) == 0u; /* compressed or encrypted */
            extra = (header[9] & 0x20u) ? 1u : 0u;
        } else {
            size = frame_size_v4(reader, header + 4);
            readable = (header[9] & 0x0Cu) == 0u;
            extra = ((header[9] & 0x40u) ? 1u : 0u) + ((header[9] & 0x01u) ? 4u : 0u);
            unsync = all_unsync || (header[9] & 0x02u);
        }

        Field field = id3_field(id, version);
        if (field == FIELD_NONE || !readable || size <= extra) {
            tag_skip(reader, size);
            continue;
        }
        uint8_t data[4u * TRACK_TEXT_SIZE];
        tag_skip(reader, extra);
        size -= extra;
        size_t length = tag_read(reader, data, size < sizeof(data) ? size : sizeof(data));
        tag_skip(reader, size - (uint32_t)length);
        store_id3_text(tags, field, data, unsync ? remove_unsync(data, length) : length);
    }
}

/* Read the ID3v2 tag at `start`, if there is one. Returns where it ends. */
static long read_id3v2(FILE *file, long start, TrackTags *tags) {
    uint8_t header[10];
    if (!read_at(file, start, header, sizeof(header)) || memcmp(header, "ID3", 3u) != 0) {
        return start;
    }
    int version = header[3];
    uint8_t flags = header[5];
    TagReader reader = { .file = file, .at = start + 10 };
    reader.end = reader.at + (long)syncsafe(header + 6);
    long next = reader.end + ((version == 4 && (flags & 0x10u)) ? 10 : 0);

    if (!tags || version < 2 || version > 4 || (version == 2 && (flags & 0x40u))) {
        return next;
    }
    reader.unsync = (version < 4) && (flags & 0x80u);
    if (version > 2 && (flags & 0x40u)) { /* extended header */
        uint8_t size[4];
        if (tag_read(&reader, size, 4u) != 4u) {
            return next;
        }
        uint32_t rest = (version == 3) ? be32(size) : syncsafe(size);
        tag_skip(&reader, (version == 3) ? rest : (rest > 4u ? rest - 4u : 0u));
    }
    read_frames(&reader, version, version == 4 && (flags & 0x80u), tags);
    return next;
}

static long skip_id3v2(FILE *file, TrackTags *tags) {
    long offset = 0;
    for (;;) {
        long next = read_id3v2(file, offset, tags);
        if (next <= offset) {
            return offset;
        }
        offset = next;
    }
}

long TrackTags_AudioOffset(FILE *file) {
    return skip_id3v2(file, NULL);
}

/* --- ID3v1 ------------------------------------------------------------ */

static bool read_id3v1(FILE *file, long file_size, TrackTags *tags) {
    uint8_t tag[128];
    if (file_size < 128 || !read_at(file, file_size - 128, tag, sizeof(tag)) ||
        memcmp(tag, "TAG", 3u) != 0) {
        return false;
    }
    char value[TRACK_TEXT_SIZE];
    from_latin1(value, sizeof(value), tag + 3, 30u);
    store(tags, FIELD_TITLE, value);
    from_latin1(value, sizeof(value), tag + 33, 30u);
    store(tags, FIELD_ARTIST, value);
    from_latin1(value, sizeof(value), tag + 63, 30u);
    store(tags, FIELD_ALBUM, value);
    if (tags->track == 0u && tag[125] == 0u) {
        tags->track = tag[126];
    }
    return true;
}

/* --- MP3 length ------------------------------------------------------- */

typedef struct {
    uint32_t rate;
    uint32_t samples; /* per frame */
    uint32_t bitrate; /* bit/s */
    uint32_t bytes;
    size_t info;      /* where a Xing header would be */
} Mp3Frame;

static bool parse_mp3_header(const uint8_t *h, Mp3Frame *frame) {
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
    uint32_t padding = (h[2] >> 1) & 1u;
    frame->bytes = (layer == 1u)
        ? (12u * frame->bitrate / frame->rate + padding) * 4u
        : frame->samples / 8u * frame->bitrate / frame->rate + padding;
    frame->info = 4u + (half ? (mono ? 9u : 17u) : (mono ? 17u : 32u));
    return true;
}

static uint32_t mp3_seconds(FILE *file, long start, long end) {
    uint8_t *data = malloc(4096u);
    if (!data) {
        return 0u;
    }
    size_t length = (fseek(file, start, SEEK_SET) == 0) ? fread(data, 1u, 4096u, file) : 0u;
    Mp3Frame frame = {0};
    uint32_t seconds = 0u;

    for (size_t i = 0u; i + 4u <= length; ++i) {
        Mp3Frame next;
        if (!parse_mp3_header(data + i, &frame)) {
            continue;
        }
        size_t after = i + frame.bytes;
        if (after + 4u <= length && (!parse_mp3_header(data + after, &next) || next.rate != frame.rate)) {
            continue; /* looked like a frame, but is not */
        }
        const uint8_t *info = data + i + frame.info;
        uint64_t frames = 0u;
        if (i + frame.info + 12u <= length &&
            (memcmp(info, "Xing", 4u) == 0 || memcmp(info, "Info", 4u) == 0) && (info[7] & 1u)) {
            frames = be32(info + 8);
        } else if (i + 36u + 18u <= length && memcmp(data + i + 36u, "VBRI", 4u) == 0) {
            frames = be32(data + i + 36u + 14u);
        }
        if (frames > 0u) {
            seconds = (uint32_t)((frames * frame.samples + frame.rate / 2u) / frame.rate);
        } else {
            uint64_t bits = 8u * (uint64_t)(end - start - (long)i);
            seconds = (uint32_t)((bits + frame.bitrate / 2u) / frame.bitrate);
        }
        break;
    }
    free(data);
    return seconds;
}

/* --- FLAC ------------------------------------------------------------- */

static Field comment_field(const char *key) {
    static const struct {
        const char *key;
        Field field;
    } fields[] = {
        { "TITLE", FIELD_TITLE },
        { "ARTIST", FIELD_ARTIST },
        { "ALBUM", FIELD_ALBUM },
        { "ALBUMARTIST", FIELD_ALBUM_ARTIST },
        { "ALBUM ARTIST", FIELD_ALBUM_ARTIST },
        { "TRACKNUMBER", FIELD_TRACK },
        { "DISCNUMBER", FIELD_DISC },
        { "COMPILATION", FIELD_COMPILATION },
    };
    for (size_t i = 0u; i < sizeof(fields) / sizeof(fields[0]); ++i) {
        if (strcmp(key, fields[i].key) == 0) {
            return fields[i].field;
        }
    }
    return FIELD_NONE;
}

static void read_comments(FILE *file, long at, long end, TrackTags *tags) {
    uint8_t word[4];
    if (!read_at(file, at, word, 4u)) {
        return;
    }
    uint32_t vendor = le32(word);
    if (vendor > (uint32_t)(end - at)) {
        return;
    }
    at += 4 + (long)vendor;
    if (!read_at(file, at, word, 4u)) {
        return;
    }
    uint32_t count = le32(word);
    at += 4;

    while (count-- > 0u && at + 4 <= end && read_at(file, at, word, 4u)) {
        uint32_t length = le32(word);
        at += 4;
        if (length > (uint32_t)(end - at)) {
            return;
        }
        char entry[16 + 4 * TRACK_TEXT_SIZE];
        size_t wanted = length < sizeof(entry) - 1u ? length : sizeof(entry) - 1u;
        if (fread(entry, 1u, wanted, file) != wanted) {
            return;
        }
        entry[wanted] = '\0';
        at += (long)length;

        char *value = strchr(entry, '=');
        if (!value) {
            continue;
        }
        *value++ = '\0';
        for (char *c = entry; *c; ++c) {
            *c = (char)toupper((unsigned char)*c);
        }
        Field field = comment_field(entry);
        if (field != FIELD_NONE) {
            char text[TRACK_TEXT_SIZE];
            TrackText_FromUtf8(text, sizeof(text), value);
            store(tags, field, text);
        }
    }
}

static void read_flac(FILE *file, long at, long file_size, TrackTags *tags) {
    uint8_t header[4];
    at += 4; /* "fLaC" */
    do {
        if (!read_at(file, at, header, 4u)) {
            return;
        }
        at += 4;
        long length = ((long)header[1] << 16) | ((long)header[2] << 8) | header[3];
        if (length > file_size - at) {
            return;
        }
        unsigned type = header[0] & 0x7Fu;
        uint8_t info[18];
        if (type == 0u && length >= (long)sizeof(info) && read_at(file, at, info, sizeof(info))) {
            uint32_t rate = ((uint32_t)info[10] << 12) | ((uint32_t)info[11] << 4) | (info[12] >> 4);
            uint64_t samples = ((uint64_t)(info[13] & 0x0Fu) << 32) | be32(info + 14);
            tags->seconds = rate ? (uint32_t)((samples + rate / 2u) / rate) : 0u;
        } else if (type == 4u) {
            read_comments(file, at, at + length, tags);
        }
        at += length;
    } while (!(header[0] & 0x80u));
}

/* --- Entry point ------------------------------------------------------ */

bool TrackTags_Read(const char *path, TrackTags *tags) {
    memset(tags, 0, sizeof(*tags));
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }

    bool known = false;
    long file_size = (fseek(file, 0, SEEK_END) == 0) ? ftell(file) : 0;
    long start = skip_id3v2(file, tags);
    uint8_t marker[4];
    if (read_at(file, start, marker, 4u) && memcmp(marker, "fLaC", 4u) == 0) {
        read_flac(file, start, file_size, tags);
        known = true;
    } else {
        long end = file_size - (read_id3v1(file, file_size, tags) ? 128 : 0);
        tags->seconds = mp3_seconds(file, start, end);
        known = tags->seconds > 0u;
    }
    (void)fclose(file);
    return known;
}
