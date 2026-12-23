#include "core/audio/mp4_file.h"

#include <string.h>

#define MAX_BOXES 4000u /* a damaged file must not keep us busy for ever */

#define BOX(name) MP4_BOX(name[0], name[1], name[2], name[3])

typedef struct {
    uint32_t type;
    long body, end;
} Box;

/* Used while reading the tree. */
typedef struct {
    Mp4File *mp4;
    Mp4Window window;
    unsigned boxes;
    uint32_t movie_timescale;
    uint64_t edit_duration; /* in that */
    uint64_t edit_start;    /* in the track's own */
    bool edited;
} Reader;

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t be16(const uint8_t *p) {
    return ((uint32_t)p[0] << 8) | p[1];
}

static uint64_t be64(const uint8_t *p) {
    return ((uint64_t)be32(p) << 32) | be32(p + 4);
}

/* `size` bytes at `at`, or NULL if the file ends before that. */
static const uint8_t *fetch(const Mp4File *mp4, Mp4Window *window, long at, size_t size) {
    if (at < 0 || size > sizeof(window->data) || at > mp4->file_size - (long)size) {
        return NULL;
    }
    if (at < window->at || at + (long)size > window->at + (long)window->size) {
        long left = mp4->file_size - at;
        size_t wanted = left < (long)sizeof(window->data) ? (size_t)left : sizeof(window->data);
        window->at = at;
        window->size = fseek(mp4->file, at, SEEK_SET) == 0
                           ? fread(window->data, 1u, wanted, mp4->file) : 0u;
        if (window->size < size) {
            window->size = 0u;
            return NULL;
        }
    }
    return window->data + (at - window->at);
}

/* The box at `at`, inside one that ends at `end`. */
static bool read_box(const Mp4File *mp4, Mp4Window *window, long at, long end, Box *box) {
    const uint8_t *header;
    if (at > end - 8 || !(header = fetch(mp4, window, at, 8u))) {
        return false;
    }
    uint64_t size = be32(header);
    long body = at + 8;
    box->type = be32(header + 4);
    if (size == 1u) {
        if (at > end - 16 || !(header = fetch(mp4, window, at + 8, 8u))) {
            return false;
        }
        size = be64(header);
        body += 8;
    } else if (size == 0u) {
        size = (uint64_t)(end - at); /* the rest */
    }
    if (size < (uint64_t)(body - at)) {
        return false;
    }
    box->body = body;
    box->end = size < (uint64_t)(end - at) ? at + (long)size : end; /* the file may be cut short */
    return true;
}

static bool next_box(Reader *r, long *at, long end, Box *box) {
    if (++r->boxes > MAX_BOXES || !read_box(r->mp4, &r->window, *at, end, box)) {
        return false;
    }
    *at = box->end;
    return true;
}

/* `box` may be the parent itself, to go down one level. */
static bool find_box(Reader *r, const Box *parent, uint32_t type, Box *box) {
    const long end = parent->end;
    for (long at = parent->body; next_box(r, &at, end, box);) {
        if (box->type == type) {
            return true;
        }
    }
    return false;
}

/* The first `size` bytes in a box. */
static const uint8_t *contents(Reader *r, const Box *box, size_t size) {
    return box->body <= box->end - (long)size ? fetch(r->mp4, &r->window, box->body, size) : NULL;
}

/* --- The audio track ------------------------------------------------------ */

static bool set_config(Mp4File *mp4, Mp4Codec codec, const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > sizeof(mp4->config)) {
        return false;
    }
    memcpy(mp4->config, data, size);
    mp4->config_size = (uint32_t)size;
    mp4->codec = codec;
    return true;
}

/* An MPEG-4 descriptor: a tag, then the size in up to four 7-bit pieces. */
static bool open_descriptor(const uint8_t **p, const uint8_t **end, uint8_t tag) {
    if (*end - *p < 2 || *(*p)++ != tag) {
        return false;
    }
    size_t size = 0u;
    for (int i = 0; i < 4; ++i) {
        if (*p == *end) {
            return false;
        }
        uint8_t byte = *(*p)++;
        size = (size << 7) | (byte & 0x7Fu);
        if (!(byte & 0x80u)) {
            break;
        }
    }
    if (size < (size_t)(*end - *p)) {
        *end = *p + size;
    }
    return true;
}

static void read_esds(Reader *r, const Box *box) {
    long size = box->end - box->body;
    size = size < 200 ? size : 200;
    const uint8_t *p = size > 4 ? contents(r, box, (size_t)size) : NULL;
    if (!p) {
        return;
    }
    const uint8_t *end = p + size;
    p += 4;
    if (!open_descriptor(&p, &end, 3u) || end - p < 3) {
        return;
    }
    uint8_t flags = p[2];
    p += 3;
    p += (flags & 0x80u) ? 2 : 0;
    if (flags & 0x40u) {
        if (p >= end) {
            return;
        }
        p += 1 + p[0];
    }
    p += (flags & 0x20u) ? 2 : 0;
    if (p >= end || !open_descriptor(&p, &end, 4u) || end - p < 13) {
        return;
    }
    uint8_t object = p[0]; /* MPEG-4 audio, or one of the MPEG-2 AAC profiles */
    p += 13;
    if ((object == 0x40u || (object >= 0x66u && object <= 0x68u)) && open_descriptor(&p, &end, 5u)) {
        (void)set_config(r->mp4, MP4_AAC, p, (size_t)(end - p));
    }
}

/* What follows the fixed part of an entry in stsd. */
static void read_codec_boxes(Reader *r, long at, long end, int depth) {
    Box box;
    while (next_box(r, &at, end, &box)) {
        if (box.type == BOX("esds")) {
            read_esds(r, &box);
        } else if (box.type == BOX("alac")) {
            const uint8_t *config = contents(r, &box, 4u + 24u);
            (void)set_config(r->mp4, MP4_ALAC, config ? config + 4 : NULL, 24u);
        } else if (box.type == BOX("wave") && depth == 0) {
            read_codec_boxes(r, box.body, box.end, 1); /* QuickTime wraps it once more */
        } else if (box.type == BOX("sinf")) {
            r->mp4->codec = MP4_PROTECTED;
        }
        if (r->mp4->codec != MP4_OTHER) {
            break;
        }
    }
}

static void read_stsd(Reader *r, const Box *stsd) {
    Box entry;
    long at = stsd->body + 8;
    if (!next_box(r, &at, stsd->end, &entry)) {
        return;
    }
    const uint8_t *head = contents(r, &entry, 28u);
    if (!head) {
        return;
    }
    unsigned version = be16(head + 8);
    r->mp4->channels = be16(head + 16);
    if (entry.type == BOX("drms") || entry.type == BOX("enca") || entry.type == BOX("drmi")) {
        r->mp4->codec = MP4_PROTECTED;
    } else if (entry.type == BOX("mp4a") || entry.type == BOX("alac")) {
        long extra = version == 1u ? 16 : version == 2u ? 36 : 0;
        read_codec_boxes(r, entry.body + 28 + extra, entry.end, 0);
    }
}

/* The list of packets, and how long they are. */
static bool read_stbl(Reader *r, const Box *stbl) {
    Mp4File *mp4 = r->mp4;
    Box box;
    for (long at = stbl->body; next_box(r, &at, stbl->end, &box);) {
        const uint8_t *head = contents(r, &box, 8u);
        if (!head) {
            continue;
        }
        Mp4Table table = { box.body + 8, be32(head + 4) };
        uint32_t room = (uint32_t)(box.end - box.body - 8);
        if (box.type == BOX("stsd")) {
            read_stsd(r, &box);
        } else if (box.type == BOX("stsc")) {
            mp4->chunk_runs = table;
            mp4->chunk_runs.count = table.count < room / 12u ? table.count : room / 12u;
        } else if (box.type == BOX("stco") || box.type == BOX("co64")) {
            mp4->long_offsets = (box.type == BOX("co64"));
            room /= mp4->long_offsets ? 8u : 4u;
            mp4->chunks = table;
            mp4->chunks.count = table.count < room ? table.count : room;
        } else if (box.type == BOX("stsz") && (head = contents(r, &box, 12u))) {
            mp4->fixed_size = be32(head + 4);
            mp4->sizes.at = box.body + 12;
            mp4->sizes.count = be32(head + 8);
            room = (room - 4u) / 4u;
            if (mp4->fixed_size == 0u && mp4->sizes.count > room) {
                mp4->sizes.count = room;
            }
        } else if (box.type == BOX("stts")) {
            uint32_t entries = table.count < room / 8u ? table.count : room / 8u;
            entries = entries < 100000u ? entries : 0u;
            for (uint32_t i = 0u; i < entries; ++i) {
                const uint8_t *entry = fetch(mp4, &r->window, table.at + 8 * (long)i, 8u);
                if (!entry) {
                    break;
                }
                mp4->duration += (uint64_t)be32(entry) * be32(entry + 4);
            }
        }
    }
    mp4->packets = mp4->sizes.count;
    return mp4->packets > 0u && mp4->chunks.count > 0u && mp4->chunk_runs.count > 0u;
}

/* Which part of the track to play. */
static void read_edits(Reader *r, const Box *edts) {
    Box elst;
    const uint8_t *head;
    if (!find_box(r, edts, BOX("elst"), &elst) || !(head = contents(r, &elst, 8u))) {
        return;
    }
    const bool wide = head[0] == 1u;
    const long size = wide ? 20 : 12;
    uint32_t count = be32(head + 4);
    for (uint32_t i = 0u; i < count && i < 10u; ++i) {
        long at = elst.body + 8 + size * (long)i;
        const uint8_t *entry = at <= elst.end - size ? fetch(r->mp4, &r->window, at, (size_t)size) : NULL;
        if (!entry) {
            return;
        }
        uint64_t duration = wide ? be64(entry) : be32(entry);
        uint64_t start = wide ? be64(entry + 8) : be32(entry + 4);
        if (start == (wide ? UINT64_MAX : 0xFFFFFFFFu)) {
            continue; /* an empty edit: silence before the track */
        }
        r->edited = true;
        r->edit_duration = duration;
        r->edit_start = start;
        return;
    }
}

static bool read_track(Reader *r, const Box *trak) {
    Mp4File *mp4 = r->mp4;
    Box mdia, box;
    const uint8_t *head;
    if (!find_box(r, trak, BOX("mdia"), &mdia) || !find_box(r, &mdia, BOX("hdlr"), &box) ||
        !(head = contents(r, &box, 12u)) || be32(head + 8) != BOX("soun")) {
        return false;
    }
    if (!find_box(r, &mdia, BOX("mdhd"), &box) || !(head = contents(r, &box, 24u))) {
        return false;
    }
    uint32_t timescale = be32(head + (head[0] == 1u ? 20 : 12));
    if (timescale == 0u || !find_box(r, &mdia, BOX("minf"), &box) ||
        !find_box(r, &box, BOX("stbl"), &box) || !read_stbl(r, &box)) {
        return false;
    }
    mp4->timescale = timescale;
    r->edited = false;
    if (find_box(r, trak, BOX("edts"), &box)) {
        read_edits(r, &box);
    }
    return true;
}

/* --- What to play of it --------------------------------------------------- */

/* iTunes's own note: hexadecimal numbers, of which the second is the delay, the
 * third the padding and the fourth the length. */
static bool read_itunsmpb(const Mp4File *mp4, Mp4Window *window, const Mp4Tag *tag,
                          uint64_t *delay, uint64_t *length) {
    size_t size = tag->size < sizeof(window->data) ? tag->size : sizeof(window->data);
    const uint8_t *text = fetch(mp4, window, tag->at, size);
    uint64_t values[4] = {0};
    size_t i = 0u;
    for (int n = 0; n < 4; ++n) {
        while (text && i < size && text[i] == ' ') {
            ++i;
        }
        size_t digits = 0u;
        for (; text && i < size && text[i] != ' '; ++i, ++digits) {
            uint8_t c = text[i];
            unsigned digit = (c >= '0' && c <= '9') ? (unsigned)c - '0' : (c >= 'A' && c <= 'F') ? (unsigned)c - 'A' + 10u
                           : (c >= 'a' && c <= 'f') ? (unsigned)c - 'a' + 10u : 16u;
            if (digit > 15u) {
                return false;
            }
            values[n] = (values[n] << 4) | digit;
        }
        if (digits == 0u || digits > 16u) {
            return false;
        }
    }
    *delay = values[1];
    *length = values[3];
    return true;
}

static void find_music(Reader *r) {
    Mp4File *mp4 = r->mp4;
    Mp4Tag tag = {0};
    for (long at = mp4->tags; Mp4File_NextTag(mp4, &at, &tag);) {
        if (tag.type == BOX("----") && strcmp(tag.name, "iTunSMPB") == 0 &&
            read_itunsmpb(mp4, &r->window, &tag, &mp4->delay, &mp4->length) &&
            mp4->length > 0u && mp4->delay < mp4->duration &&
            mp4->length <= mp4->duration - mp4->delay) {
            return;
        }
    }
    mp4->delay = mp4->length = 0u;
    if (r->edited && r->edit_start < mp4->duration) {
        mp4->delay = r->edit_start;
    }
    mp4->length = mp4->duration - mp4->delay;
    /* The length of the edit counts in units of the film, which can be long. */
    if (r->edited && r->movie_timescale > 0u && r->edit_duration > 0u &&
        r->edit_duration < UINT64_MAX / 0x100000000u) {
        uint64_t units = r->edit_duration + (r->movie_timescale < mp4->timescale ? 1u : 0u);
        uint64_t length = (units * mp4->timescale + r->movie_timescale - 1u) / r->movie_timescale;
        mp4->length = length < mp4->length ? length : mp4->length;
    }
}

bool Mp4File_Read(FILE *file, long start, long file_size, Mp4File *mp4) {
    memset(mp4, 0, sizeof(*mp4));
    mp4->file = file;
    mp4->file_size = file_size;
    Reader r = { .mp4 = mp4 };
    const Box whole = { 0u, start, file_size };
    Box moov, box;
    const uint8_t *head;
    if (!find_box(&r, &whole, BOX("moov"), &moov)) {
        return false;
    }
    if (find_box(&r, &moov, BOX("mvhd"), &box) && (head = contents(&r, &box, 24u))) {
        r.movie_timescale = be32(head + (head[0] == 1u ? 20 : 12));
    }

    /* The first track with audio that we can play, or else any with audio. */
    bool found = false;
    for (long at = moov.body; mp4->codec <= MP4_PROTECTED && next_box(&r, &at, moov.end, &box);) {
        if (box.type == BOX("trak")) {
            const Mp4File before = *mp4;
            *mp4 = (Mp4File){ .file = file, .file_size = file_size };
            if (read_track(&r, &box)) {
                found = true;
            } else {
                *mp4 = before;
            }
        }
    }
    if (!found) {
        return false;
    }

    if (find_box(&r, &moov, BOX("udta"), &box) && find_box(&r, &box, BOX("meta"), &box)) {
        /* QuickTime leaves out the version that comes before the contents. */
        head = contents(&r, &box, 8u);
        box.body += (head && be32(head + 4) != BOX("hdlr")) ? 4 : 0;
        if (find_box(&r, &box, BOX("ilst"), &box)) {
            mp4->tags = box.body;
            mp4->tags_end = box.end;
        }
    }
    find_music(&r);
    return true;
}

/* --- Packets --------------------------------------------------------------- */

void Mp4Packets_Start(Mp4Packets *p, const Mp4File *mp4) {
    memset(p, 0, sizeof(*p));
    p->mp4 = mp4;
    (void)Mp4Packets_Seek(p, 0u);
}

/* Entry `run` of stsc: from which chunk on there are how many packets in each. */
static bool load_run(Mp4Packets *p, uint32_t run, uint32_t *first, uint32_t *per_chunk) {
    const uint8_t *entry = run < p->mp4->chunk_runs.count
        ? fetch(p->mp4, &p->chunk_runs, p->mp4->chunk_runs.at + 12 * (long)run, 8u) : NULL;
    if (!entry || be32(entry) == 0u) {
        return false;
    }
    *first = be32(entry) - 1u;
    *per_chunk = be32(entry + 4);
    return true;
}

/* Set the packets per chunk for p->run, and the chunk where the next run starts. */
static bool enter_run(Mp4Packets *p) {
    uint32_t first, next, unused;
    if (!load_run(p, p->run, &first, &p->chunk_packets) || p->chunk_packets == 0u) {
        return false;
    }
    p->run_end = p->mp4->chunks.count;
    if (load_run(p, p->run + 1u, &next, &unused) && next < p->run_end) {
        p->run_end = next;
    }
    return p->run_end > first;
}

static bool load_chunk(Mp4Packets *p) {
    const Mp4File *mp4 = p->mp4;
    const long size = mp4->long_offsets ? 8 : 4;
    const uint8_t *entry = p->chunk < mp4->chunks.count
        ? fetch(mp4, &p->chunks, mp4->chunks.at + size * (long)p->chunk, (size_t)size) : NULL;
    if (!entry) {
        return false;
    }
    uint64_t offset = mp4->long_offsets ? be64(entry) : be32(entry);
    p->in_chunk = 0u;
    p->at = offset < (uint64_t)mp4->file_size ? (long)offset : mp4->file_size;
    return true;
}

static bool packet_size(Mp4Packets *p, uint32_t packet, uint32_t *size) {
    const Mp4File *mp4 = p->mp4;
    *size = mp4->fixed_size;
    if (*size == 0u) {
        const uint8_t *entry = fetch(mp4, &p->sizes, mp4->sizes.at + 4 * (long)packet, 4u);
        if (!entry) {
            return false;
        }
        *size = be32(entry);
    }
    return true;
}

static void advance(Mp4Packets *p, uint32_t size) {
    p->packet++;
    p->in_chunk++;
    p->at = size < (uint64_t)(p->mp4->file_size - p->at) ? p->at + (long)size : p->mp4->file_size;
}

bool Mp4Packets_Seek(Mp4Packets *p, uint32_t packet) {
    uint32_t before = 0u, first, unused;
    p->packet = p->mp4->packets; /* the end, unless the tables make sense */
    if (packet >= p->mp4->packets) {
        return packet == p->mp4->packets;
    }
    for (p->run = 0u;; ++p->run) {
        if (!enter_run(p) || !load_run(p, p->run, &first, &unused)) {
            return false;
        }
        uint64_t in_run = (uint64_t)(p->run_end - first) * p->chunk_packets;
        if (packet - before < in_run) {
            break;
        }
        before += (uint32_t)in_run;
    }
    p->chunk = first + (packet - before) / p->chunk_packets;
    if (!load_chunk(p)) {
        return false;
    }
    p->packet = packet - (packet - before) % p->chunk_packets;
    while (p->packet < packet) {
        uint32_t size;
        if (!packet_size(p, p->packet, &size)) {
            p->packet = p->mp4->packets;
            return false;
        }
        advance(p, size);
    }
    return true;
}

bool Mp4Packets_Next(Mp4Packets *p, long *at, uint32_t *size) {
    if (p->packet >= p->mp4->packets) {
        return false;
    }
    if (p->in_chunk >= p->chunk_packets) {
        p->chunk++;
        if (p->chunk >= p->run_end) {
            p->run++;
            if (!enter_run(p)) {
                p->packet = p->mp4->packets;
                return false;
            }
        }
        if (!load_chunk(p)) {
            p->packet = p->mp4->packets;
            return false;
        }
    }
    if (!packet_size(p, p->packet, size)) {
        p->packet = p->mp4->packets;
        return false;
    }
    *at = p->at;
    advance(p, *size);
    return true;
}

/* --- Tags ------------------------------------------------------------------- */

bool Mp4File_NextTag(const Mp4File *mp4, long *at, Mp4Tag *tag) {
    Mp4Window window = { .size = 0u };
    Box item, box;
    while (*at > 0 && tag->boxes < MAX_BOXES && read_box(mp4, &window, *at, mp4->tags_end, &item)) {
        *at = item.end;
        *tag = (Mp4Tag){ .type = item.type, .boxes = tag->boxes + 1u };
        for (long in = item.body; ++tag->boxes < MAX_BOXES && read_box(mp4, &window, in, item.end, &box);
             in = box.end) {
            long size = box.end - box.body;
            const uint8_t *data;
            if (box.type == BOX("name") && size > 4 && size - 4 < (long)sizeof(tag->name) &&
                (data = fetch(mp4, &window, box.body, (size_t)size))) {
                memset(tag->name, 0, sizeof(tag->name));
                memcpy(tag->name, data + 4, (size_t)size - 4u);
            } else if (box.type == BOX("data") && size >= 8 &&
                       (data = fetch(mp4, &window, box.body, 4u))) {
                tag->format = be32(data) & 0xFFFFFFu;
                tag->at = box.body + 8;
                tag->size = (uint32_t)(size - 8);
                break;
            }
        }
        if (tag->at > 0) {
            return true;
        }
    }
    return false;
}
