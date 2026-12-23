#include "nuno/track_tags.h"

#include "nuno/latin.h"

#include "core/audio/mp3_frame.h"
#include "core/audio/mp4_file.h"
#include "core/audio/pcm_file.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* --- Text ------------------------------------------------------------- */

typedef struct {
    char *data;
    size_t size;
    size_t length;
    size_t last;         /* where the last character starts */
    uint32_t character;  /* and what it is */
} Text;

static void put_character(Text *text, uint32_t c) {
    char bytes[3];
    size_t count = Latin_Encode(c, bytes);
    bool blank = (text->length == 0u || text->data[text->length - 1u] == ' ');
    if ((c == ' ' && blank) || text->length + count >= text->size) {
        return;
    }
    text->last = text->length;
    text->character = c;
    memcpy(text->data + text->length, bytes, count);
    text->length += count;
    text->data[text->length] = '\0';
}

/* Keep what the font can draw. Punctuation that differs only in style becomes
 * plain, so that names spelt with either sort of apostrophe are one name. */
static void put_unicode(Text *text, uint32_t c) {
    const char *plain = Latin_Plain(c);
    if (plain) {
        while (*plain) {
            put_character(text, (uint8_t)*plain++);
        }
    } else if (c < 0x20u || c == 0x7Fu || (c >= 0x2000u && c <= 0x200Au)) {
        put_character(text, ' ');
    } else if (c >= 0x300u && c <= 0x36Fu) {
        /* An accent stored after its letter, as macOS does in file names. */
        uint32_t joined = text->length ? Latin_Join(text->character, c) : 0u;
        if (joined) {
            text->length = text->last;
            text->data[text->length] = '\0';
            put_character(text, joined);
        }
    } else if (c < 0x7Fu || (c >= 0xA1u && c <= 0x17Fu) || (c >= 0x218u && c <= 0x21Bu) ||
               c == 0x20ACu || c == 0x2122u || c == 0x266Au) {
        put_character(text, c);
    } else if (!(c >= 0x200Bu && c <= 0x200Fu)) {
        put_character(text, '?');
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
    FIELD_GENRE,
    FIELD_COMPOSER,
} Field;

/* ID3v1 has numbers for genres, and later formats kept them. */
static const char *genre_name(unsigned number) {
    static const char names[] =
        "Blues\0Classic Rock\0Country\0Dance\0Disco\0Funk\0Grunge\0Hip-Hop\0Jazz\0Metal\0"
        "New Age\0Oldies\0Other\0Pop\0R&B\0Rap\0Reggae\0Rock\0Techno\0Industrial\0"
        "Alternative\0Ska\0Death Metal\0Pranks\0Soundtrack\0Euro-Techno\0Ambient\0Trip-Hop\0"
        "Vocal\0Jazz+Funk\0Fusion\0Trance\0Classical\0Instrumental\0Acid\0House\0Game\0"
        "Sound Clip\0Gospel\0Noise\0Alternative Rock\0Bass\0Soul\0Punk\0Space\0Meditative\0"
        "Instrumental Pop\0Instrumental Rock\0Ethnic\0Gothic\0Darkwave\0Techno-Industrial\0"
        "Electronic\0Pop-Folk\0Eurodance\0Dream\0Southern Rock\0Comedy\0Cult\0Gangsta\0"
        "Top 40\0Christian Rap\0Pop/Funk\0Jungle\0Native American\0Cabaret\0New Wave\0"
        "Psychedelic\0Rave\0Showtunes\0Trailer\0Lo-Fi\0Tribal\0Acid Punk\0Acid Jazz\0Polka\0"
        "Retro\0Musical\0Rock & Roll\0Hard Rock\0Folk\0Folk-Rock\0National Folk\0Swing\0"
        "Fast Fusion\0Bebop\0Latin\0Revival\0Celtic\0Bluegrass\0Avantgarde\0Gothic Rock\0"
        "Progressive Rock\0Psychedelic Rock\0Symphonic Rock\0Slow Rock\0Big Band\0Chorus\0"
        "Easy Listening\0Acoustic\0Humour\0Speech\0Chanson\0Opera\0Chamber Music\0Sonata\0"
        "Symphony\0Booty Bass\0Primus\0Porn Groove\0Satire\0Slow Jam\0Club\0Tango\0Samba\0"
        "Folklore\0Ballad\0Power Ballad\0Rhythmic Soul\0Freestyle\0Duet\0Punk Rock\0"
        "Drum Solo\0A Cappella\0Euro-House\0Dance Hall\0Goa\0Drum & Bass\0Club-House\0"
        "Hardcore\0Terror\0Indie\0BritPop\0Afro-Punk\0Polsk Punk\0Beat\0"
        "Christian Gangsta Rap\0Heavy Metal\0Black Metal\0Crossover\0Contemporary Christian\0"
        "Christian Rock\0Merengue\0Salsa\0Thrash Metal\0Anime\0JPop\0Synthpop\0Abstract\0"
        "Art Rock\0Baroque\0Bhangra\0Big Beat\0Breakbeat\0Chillout\0Downtempo\0Dub\0EBM\0"
        "Eclectic\0Electro\0Electroclash\0Emo\0Experimental\0Garage\0Global\0IDM\0Illbient\0"
        "Industro-Goth\0Jam Band\0Krautrock\0Leftfield\0Lounge\0Math Rock\0New Romantic\0"
        "Nu-Breakz\0Post-Punk\0Post-Rock\0Psytrance\0Shoegaze\0Space Rock\0Trop Rock\0"
        "World Music\0Neoclassical\0Audiobook\0Audio Theatre\0Neue Deutsche Welle\0Podcast\0"
        "Indie Rock\0G-Funk\0Dubstep\0Garage Rock\0Psybient\0";
    const char *name = names;
    for (; number > 0u && *name; --number) {
        name += strlen(name) + 1u;
    }
    return name; /* empty after the last one */
}

/* "17", "(17)" and "(17)Whatever", in which the text says it better. */
static const char *read_genre(const char *value) {
    const char *digits = value + (value[0] == '(');
    size_t count = strspn(digits, "0123456789");
    const char *rest = digits + count;
    if (count == 0u || count > 3u || (value[0] == '(' ? *rest++ != ')' : *rest != '\0')) {
        return value + (value[0] == '(' && value[1] == '('); /* "((" stands for "(" */
    }
    const char *name = genre_name((unsigned)strtoul(digits, NULL, 10));
    return (*rest && *rest != '(') || !*name ? rest : name;
}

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
        case FIELD_GENRE:        text = tags->genre; value = read_genre(value); break;
        case FIELD_COMPOSER:     text = tags->composer; break;
        default: break;
    }
    if (text && text[0] == '\0') {
        strcpy(text, value); /* both are TRACK_TEXT_SIZE */
    }
}

/* Room for the longest value that store_pair() wants: iTunNORM. */
#define VALUE_SIZE 100

/* Like strtof(), which brings double-precision arithmetic along. */
static float read_decimal(const char *text) {
    while (*text == ' ') {
        ++text;
    }
    bool negative = (*text == '-');
    text += (*text == '-' || *text == '+');
    float value = 0.0f, unit = 1.0f;
    for (bool fraction = false;; ++text) {
        if (isdigit((unsigned char)*text)) {
            value = value * 10.0f + (float)(*text - '0');
            unit *= fraction ? 10.0f : 1.0f;
        } else if ((*text == '.' || *text == ',') && !fraction) {
            fraction = true;
        } else {
            break;
        }
    }
    return (negative ? -value : value) / unit;
}

/* Tags that come as a name and a value: how loud the track is. */
static void store_pair(TrackTags *tags, const char *name, const char *value) {
    char upper[24];
    size_t length = strlen(name);
    if (length >= sizeof(upper)) {
        return;
    }
    for (size_t i = 0u; i <= length; ++i) {
        upper[i] = (char)toupper((unsigned char)name[i]);
    }
    if (strcmp(upper, "REPLAYGAIN_TRACK_GAIN") == 0) {
        float gain = read_decimal(value);
        if (fabsf(gain) <= 60.0f) { /* not for NaN either */
            tags->gain_db = gain;
            tags->has_gain = true;
        }
    } else if (strcmp(upper, "REPLAYGAIN_TRACK_PEAK") == 0) {
        float peak = read_decimal(value);
        if (peak > 0.0f && peak < 100.0f) {
            tags->peak = peak;
        }
    } else if (strcmp(upper, "ITUNNORM") == 0 && !tags->has_gain) {
        /* Sound Check: hexadecimal numbers. The first two are the power of the
         * left and right channel, where 1000 needs no change; the seventh and
         * eighth are the peaks, of 32768. */
        uint32_t numbers[8] = {0};
        for (size_t i = 0u; i < 8u; ++i) {
            char *end;
            numbers[i] = (uint32_t)strtoul(value, &end, 16);
            value = end;
        }
        uint32_t power = numbers[0] > numbers[1] ? numbers[0] : numbers[1];
        uint32_t peak = numbers[6] > numbers[7] ? numbers[6] : numbers[7];
        if (power > 0u && power < 1000000000u) {
            tags->gain_db = -10.0f * log10f((float)power / 1000.0f);
            tags->has_gain = true;
            if (tags->peak <= 0.0f && peak <= 2u * 32768u) {
                tags->peak = (float)peak / 32768.0f;
            }
        }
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
    if (reader->at >= reader->end ||
        /* On the device every seek reads 4 KB again, needed or not. */
        (ftell(reader->file) != reader->at && fseek(reader->file, reader->at, SEEK_SET) != 0)) {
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
    uint8_t scratch[256];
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
        { "TCO", "TCON", FIELD_GENRE },
        { "TCM", "TCOM", FIELD_COMPOSER },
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

static bool from_id3(char *out, size_t size, uint8_t encoding, const uint8_t *data, size_t length) {
    switch (encoding) {
        case 0u: from_latin1(out, size, data, length); return true;
        case 1u: from_utf16(out, size, data, length, false); return true;
        case 2u: from_utf16(out, size, data, length, true); return true;
        case 3u: from_utf8(out, size, data, length); return true;
        default: return false;
    }
}

static void store_id3_text(TrackTags *tags, Field field, const uint8_t *data, size_t length) {
    char value[TRACK_TEXT_SIZE];
    if (length >= 2u && from_id3(value, sizeof(value), data[0], data + 1, length - 1u)) {
        store(tags, field, value);
    }
}

/* Where text that starts at `at` ends, terminator included. */
static size_t id3_text_end(uint8_t encoding, const uint8_t *data, size_t length, size_t at) {
    const size_t width = (encoding == 1u || encoding == 2u) ? 2u : 1u;
    for (; at + width <= length; at += width) {
        if (data[at] == 0u && data[at + width - 1u] == 0u) {
            return at + width;
        }
    }
    return length;
}

/* A description, then the value. `text` is where the description starts. */
static void store_id3_pair(TrackTags *tags, const uint8_t *data, size_t length, size_t text) {
    char name[24], value[VALUE_SIZE];
    if (length <= text) {
        return;
    }
    size_t end = id3_text_end(data[0], data, length, text);
    if (from_id3(name, sizeof(name), data[0], data + text, end - text) &&
        from_id3(value, sizeof(value), data[0], data + end, length - end)) {
        store_pair(tags, name, value);
    }
}

typedef struct {
    char id[5];
    uint32_t size;  /* what comes after the header, `extra` included */
    uint32_t extra; /* bytes between the header and the contents */
    bool readable;  /* neither compressed nor encrypted */
    bool unsync;    /* by itself, as in version 2.4 */
} FrameHeader;

static bool next_frame(TagReader *reader, int version, bool all_unsync, FrameHeader *frame) {
    const size_t header_size = (version == 2) ? 6u : 10u;
    const size_t id_size = (version == 2) ? 3u : 4u;
    uint8_t header[10];
    if (tag_read(reader, header, header_size) != header_size || !is_frame_id(header, id_size)) {
        return false;
    }
    *frame = (FrameHeader){ .readable = true };
    memcpy(frame->id, header, id_size);
    if (version == 2) {
        frame->size = ((uint32_t)header[3] << 16) | ((uint32_t)header[4] << 8) | header[5];
    } else if (version == 3) {
        frame->size = be32(header + 4);
        frame->readable = (header[9] & 0xC0u) == 0u;
        frame->extra = (header[9] & 0x20u) ? 1u : 0u;
    } else {
        frame->size = frame_size_v4(reader, header + 4);
        frame->readable = (header[9] & 0x0Cu) == 0u;
        frame->extra = ((header[9] & 0x40u) ? 1u : 0u) + ((header[9] & 0x01u) ? 4u : 0u);
        frame->unsync = all_unsync || (header[9] & 0x02u);
    }
    return true;
}

static void read_frames(TagReader *reader, int version, bool all_unsync, TrackTags *tags) {
    FrameHeader frame;
    while (next_frame(reader, version, all_unsync, &frame)) {
        const Field field = id3_field(frame.id, version);
        const bool pair = strcmp(frame.id, version == 2 ? "TXX" : "TXXX") == 0;
        /* iTunes keeps its own values in comments. Those have a language too. */
        const bool comment = strcmp(frame.id, version == 2 ? "COM" : "COMM") == 0;
        if ((field == FIELD_NONE && !pair && !comment) || !frame.readable || frame.size <= frame.extra) {
            tag_skip(reader, frame.size);
            continue;
        }
        uint8_t data[4u * TRACK_TEXT_SIZE];
        tag_skip(reader, frame.extra);
        uint32_t size = frame.size - frame.extra;
        size_t length = tag_read(reader, data, size < sizeof(data) ? size : sizeof(data));
        tag_skip(reader, size - (uint32_t)length);
        length = frame.unsync ? remove_unsync(data, length) : length;
        if (field != FIELD_NONE) {
            store_id3_text(tags, field, data, length);
        } else {
            store_id3_pair(tags, data, length, comment ? 4u : 1u);
        }
    }
}

/* --- Pictures --------------------------------------------------------- */

typedef struct {
    TrackArtwork best;
    int rank; /* of that; 0 for none */
} Pictures;

/* The front cover, or else anything that is not an icon. */
static void consider_picture(Pictures *pictures, unsigned type, long at, long size, bool unsync) {
    int rank = type == 3u ? 3 : (type == 1u || type == 2u) ? 1 : 2;
    if (size > 0 && rank > pictures->rank && (uint64_t)at + (uint64_t)size <= UINT32_MAX) {
        pictures->rank = rank;
        pictures->best = (TrackArtwork){ .offset = (uint32_t)at, .size = (uint32_t)size,
                                         .unsynchronised = unsync };
    }
}

/* The picture starts after some text of any length. Everything is counted twice:
 * bytes in the file, and bytes of the frame, which can be fewer. */
static bool skip_text(TagReader *reader, uint32_t *left, bool wide) {
    uint8_t c[2] = { 0u, 0u };
    do {
        const size_t width = wide ? 2u : 1u;
        if (*left < width || tag_read(reader, c, width) != width) {
            return false;
        }
        *left -= (uint32_t)width;
    } while (c[0] != 0u || c[1] != 0u);
    return true;
}

static void read_picture(TagReader *reader, int version, uint32_t left, bool unsync, Pictures *pictures) {
    uint8_t head[4], type;
    const size_t fixed = (version == 2) ? 4u : 1u; /* encoding, then "JPG" or a MIME type */
    if (left < fixed || tag_read(reader, head, fixed) != fixed) {
        return;
    }
    left -= (uint32_t)fixed;
    if ((version > 2 && !skip_text(reader, &left, false)) || left == 0u || tag_read(reader, &type, 1u) != 1u) {
        return;
    }
    left--;
    if (!skip_text(reader, &left, head[0] == 1u || head[0] == 2u)) {
        return;
    }
    const long start = reader->at;
    tag_skip(reader, left);
    consider_picture(pictures, type, start, reader->at - start, unsync || reader->unsync);
}

static void find_id3_pictures(TagReader *reader, int version, bool all_unsync, Pictures *pictures) {
    FrameHeader frame;
    while (pictures->rank < 3 && next_frame(reader, version, all_unsync, &frame)) {
        if (strcmp(frame.id, version == 2 ? "PIC" : "APIC") != 0 || !frame.readable ||
            frame.size <= frame.extra) {
            tag_skip(reader, frame.size);
            continue;
        }
        tag_skip(reader, frame.extra);
        if (frame.unsync) {
            /* Here the size is that in the file, unlike when the whole tag is. */
            TagReader inside = *reader;
            tag_skip(reader, frame.size - frame.extra);
            inside.end = reader->at;
            inside.unsync = true;
            inside.previous = 0u;
            read_picture(&inside, version, frame.size - frame.extra, true, pictures);
        } else {
            read_picture(reader, version, frame.size - frame.extra, false, pictures);
        }
    }
}

/* --- A whole tag ------------------------------------------------------ */

/* Read the ID3v2 tag at `start`, if there is one: the text, or the pictures, or
 * neither. Returns where it ends. */
static long read_id3v2(FILE *file, long start, TrackTags *tags, Pictures *pictures) {
    uint8_t header[10];
    if (!read_at(file, start, header, sizeof(header)) || memcmp(header, "ID3", 3u) != 0) {
        return start;
    }
    int version = header[3];
    uint8_t flags = header[5];
    TagReader reader = { .file = file, .at = start + 10 };
    reader.end = reader.at + (long)syncsafe(header + 6);
    long next = reader.end + ((version == 4 && (flags & 0x10u)) ? 10 : 0);

    if ((!tags && !pictures) || version < 2 || version > 4 || (version == 2 && (flags & 0x40u))) {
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
    const bool all_unsync = version == 4 && (flags & 0x80u);
    if (tags) {
        read_frames(&reader, version, all_unsync, tags);
    } else {
        find_id3_pictures(&reader, version, all_unsync, pictures);
    }
    return next;
}

static long skip_id3v2(FILE *file, TrackTags *tags, Pictures *pictures) {
    long offset = 0;
    for (;;) {
        long next = read_id3v2(file, offset, tags, pictures);
        if (next <= offset) {
            return offset;
        }
        offset = next;
    }
}

long TrackTags_AudioOffset(FILE *file) {
    return skip_id3v2(file, NULL, NULL);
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
    store(tags, FIELD_GENRE, genre_name(tag[127]));
    return true;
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
        { "GENRE", FIELD_GENRE },
        { "COMPOSER", FIELD_COMPOSER },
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
        } else {
            store_pair(tags, entry, value);
        }
    }
}

static void read_flac_picture(FILE *file, long at, long end, Pictures *pictures) {
    uint8_t head[32];
    if (end - at < 32 || !read_at(file, at, head, 8u)) {
        return;
    }
    const uint32_t type = be32(head);
    at += 8;
    /* The MIME type, then the description. */
    for (uint32_t length = be32(head + 4), i = 0u; i < 2u; ++i) {
        if (length > (uint32_t)(end - at) || !read_at(file, at + (long)length, head, i == 0u ? 4u : 20u)) {
            return;
        }
        at += (long)length + (i == 0u ? 4 : 20);
        length = be32(head);
    }
    const uint32_t size = be32(head + 16);
    if (at < end && size <= (uint32_t)(end - at)) {
        consider_picture(pictures, type, at, (long)size, false);
    }
}

static void read_flac(FILE *file, long at, long file_size, TrackTags *tags, Pictures *pictures) {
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
        if (pictures) {
            if (type == 6u) {
                read_flac_picture(file, at, at + length, pictures);
            }
        } else if (type == 0u && length >= (long)sizeof(info) && read_at(file, at, info, sizeof(info))) {
            uint32_t rate = ((uint32_t)info[10] << 12) | ((uint32_t)info[11] << 4) | (info[12] >> 4);
            uint64_t samples = ((uint64_t)(info[13] & 0x0Fu) << 32) | be32(info + 14);
            tags->seconds = rate ? (uint32_t)((samples + rate / 2u) / rate) : 0u;
        } else if (type == 4u) {
            read_comments(file, at, at + length, tags);
        }
        at += length;
    } while (!(header[0] & 0x80u));
}

/* --- WAV and AIFF ----------------------------------------------------- */

/* Nobody agreed on an encoding for these: UTF-8 if it can be that. */
static void store_untold(TrackTags *tags, Field field, FILE *file, long at, uint32_t size) {
    uint8_t data[4u * TRACK_TEXT_SIZE];
    char value[TRACK_TEXT_SIZE];
    size = size < sizeof(data) ? size : (uint32_t)sizeof(data);
    if (!read_at(file, at, data, size)) {
        return;
    }
    bool utf8 = true;
    for (size_t i = 0u; i < size && data[i]; ++i) {
        size_t more = data[i] < 0x80u ? 0u : (data[i] & 0xE0u) == 0xC0u ? 1u
                    : (data[i] & 0xF0u) == 0xE0u ? 2u : (data[i] & 0xF8u) == 0xF0u ? 3u : size;
        utf8 &= (more < size);
        for (; utf8 && more > 0u && i + 1u < size; --more) {
            utf8 &= (data[++i] & 0xC0u) == 0x80u;
        }
    }
    if (utf8) {
        from_utf8(value, sizeof(value), data, size);
    } else {
        from_latin1(value, sizeof(value), data, size);
    }
    store(tags, field, value);
}

static void read_pcm(FILE *file, const PcmFile *pcm, TrackTags *tags) {
    static const struct {
        char id[5];
        Field field;
    } fields[] = {
        { "INAM", FIELD_TITLE },  { "IART", FIELD_ARTIST },   { "IPRD", FIELD_ALBUM },
        { "IGNR", FIELD_GENRE },  { "IMUS", FIELD_COMPOSER }, { "ITRK", FIELD_TRACK },
        { "IPRT", FIELD_TRACK },
    };
    if (pcm->id3 > 0) {
        (void)read_id3v2(file, pcm->id3, tags, NULL);
    }
    uint8_t entry[8];
    for (long at = pcm->info; at > 0 && at + 8 <= pcm->info_end && read_at(file, at, entry, 8u);) {
        uint32_t size = le32(entry + 4);
        at += 8;
        if (size > (uint32_t)(pcm->info_end - at)) {
            break;
        }
        for (size_t i = 0u; i < sizeof(fields) / sizeof(fields[0]); ++i) {
            if (memcmp(entry, fields[i].id, 4u) == 0) {
                store_untold(tags, fields[i].field, file, at, size);
            }
        }
        at += (long)size + (long)(size & 1u);
    }
    const long chunks[2] = { pcm->name, pcm->author };
    for (size_t i = 0u; i < 2u; ++i) {
        if (chunks[i] > 0 && read_at(file, chunks[i], entry, 8u)) {
            store_untold(tags, i == 0u ? FIELD_TITLE : FIELD_ARTIST, file, chunks[i] + 8, be32(entry + 4));
        }
    }
    tags->seconds = (uint32_t)((pcm->frames + pcm->rate / 2u) / pcm->rate);
}

/* --- M4A -------------------------------------------------------------- */

static void read_mp4(FILE *file, const Mp4File *mp4, TrackTags *tags) {
    static const struct {
        uint32_t type;
        Field field;
    } fields[] = {
        { MP4_BOX(0xA9, 'n', 'a', 'm'), FIELD_TITLE },
        { MP4_BOX(0xA9, 'A', 'R', 'T'), FIELD_ARTIST },
        { MP4_BOX(0xA9, 'a', 'l', 'b'), FIELD_ALBUM },
        { MP4_BOX('a', 'A', 'R', 'T'), FIELD_ALBUM_ARTIST },
        { MP4_BOX(0xA9, 'g', 'e', 'n'), FIELD_GENRE },
        { MP4_BOX(0xA9, 'w', 'r', 't'), FIELD_COMPOSER },
    };
    Mp4Tag tag = {0};
    for (long at = mp4->tags; Mp4File_NextTag(mp4, &at, &tag);) {
        uint8_t data[4u * TRACK_TEXT_SIZE];
        size_t size = tag.size < sizeof(data) ? tag.size : sizeof(data);
        if (tag.type == MP4_BOX('c', 'o', 'v', 'r') || !read_at(file, tag.at, data, size)) {
            continue;
        }
        if (tag.type == MP4_BOX('t', 'r', 'k', 'n') && size >= 4u) {
            tags->track = (uint16_t)((data[2] << 8) | data[3]);
        } else if (tag.type == MP4_BOX('d', 'i', 's', 'k') && size >= 4u) {
            tags->disc = (uint16_t)((data[2] << 8) | data[3]);
        } else if (tag.type == MP4_BOX('c', 'p', 'i', 'l') && size >= 1u) {
            tags->compilation = (data[size < 4u ? size - 1u : 0u] != 0u);
        } else if (tag.type == MP4_BOX('g', 'n', 'r', 'e') && size >= 2u) {
            unsigned number = ((unsigned)data[0] << 8) | data[1]; /* counts from 1 */
            store(tags, FIELD_GENRE, number > 0u ? genre_name(number - 1u) : "");
        } else if (tag.type == MP4_BOX('-', '-', '-', '-')) {
            char value[VALUE_SIZE];
            from_utf8(value, sizeof(value), data, size);
            store_pair(tags, tag.name, value);
        } else {
            for (size_t i = 0u; i < sizeof(fields) / sizeof(fields[0]); ++i) {
                if (tag.type == fields[i].type) {
                    char value[TRACK_TEXT_SIZE];
                    from_utf8(value, sizeof(value), data, size);
                    store(tags, fields[i].field, value);
                }
            }
        }
    }
    tags->seconds = (uint32_t)((mp4->length + mp4->timescale / 2u) / mp4->timescale);
}

static void find_mp4_picture(const Mp4File *mp4, Pictures *pictures) {
    Mp4Tag tag = {0};
    for (long at = mp4->tags; pictures->rank == 0 && Mp4File_NextTag(mp4, &at, &tag);) {
        if (tag.type == MP4_BOX('c', 'o', 'v', 'r')) {
            consider_picture(pictures, 3u, tag.at, (long)tag.size, false);
        }
    }
}

/* --- Entry points ----------------------------------------------------- */

/* Read the text or find the pictures. False if there is no audio in the file. */
static bool read_file(FILE *file, TrackTags *tags, Pictures *pictures) {
    const long file_size = (fseek(file, 0, SEEK_END) == 0) ? ftell(file) : 0;
    const long start = skip_id3v2(file, tags, pictures);
    uint8_t marker[12] = {0};
    bool aiff;
    if (fseek(file, start, SEEK_SET) != 0 || fread(marker, 1u, sizeof(marker), file) < 4u) {
        return false;
    }

    if (memcmp(marker, "fLaC", 4u) == 0) {
        read_flac(file, start, file_size, tags, pictures);
        return true;
    }
    if (PcmFile_Recognise(marker, &aiff)) {
        PcmFile pcm;
        bool known = PcmFile_Read(file, start, file_size, &pcm);
        if (known && tags) {
            read_pcm(file, &pcm, tags);
        } else if (known && pcm.id3 > 0) {
            (void)read_id3v2(file, pcm.id3, NULL, pictures);
        }
        return known;
    }
    if (memcmp(marker + 4, "ftyp", 4u) == 0 || memcmp(marker + 4, "moov", 4u) == 0 ||
        memcmp(marker + 4, "mdat", 4u) == 0) {
        Mp4File mp4;
        bool known = Mp4File_Read(file, start, file_size, &mp4) &&
                     (mp4.codec == MP4_AAC || mp4.codec == MP4_ALAC);
        if (known && tags) {
            read_mp4(file, &mp4, tags);
        } else if (known) {
            find_mp4_picture(&mp4, pictures);
        }
        return known;
    }
    if (tags) {
        Mp3Layout *layout = malloc(sizeof(*layout));
        (void)read_id3v1(file, file_size, tags);
        if (layout && Mp3Layout_Read(file, start, file_size, layout)) {
            tags->seconds = (uint32_t)((Mp3Layout_Length(layout) + layout->frame.rate / 2u) / layout->frame.rate);
        }
        free(layout);
        return tags->seconds > 0u;
    }
    return true;
}

bool TrackTags_Read(const char *path, TrackTags *tags) {
    memset(tags, 0, sizeof(*tags));
    FILE *file = fopen(path, "rb");
    if (!file) {
        return false;
    }
    bool known = read_file(file, tags, NULL);
    (void)fclose(file);
    return known;
}

bool TrackTags_FindArtwork(const char *path, TrackArtwork *art) {
    Pictures pictures = {0};
    FILE *file = fopen(path, "rb");
    if (file) {
        (void)read_file(file, NULL, &pictures);
        (void)fclose(file);
    }
    *art = pictures.best;
    return pictures.rank > 0;
}
