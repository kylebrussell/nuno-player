#include "names_db.h"

#include <string.h>

#define HEADER_SIZE 32u
#define KEY_SIZE    10u
#define ENTRY_SIZE  16u
#define FAN_SIZE    (65537u * 4u)
#define RECORD_MAX  32768u

static uint32_t le(const uint8_t *p, unsigned bytes) {
    uint32_t value = 0;
    while (bytes-- > 0u) {
        value = value << 8 | p[bytes];
    }
    return value;
}

static bool read_at(const DockFiles *files, DockFile *file, uint64_t position, void *data, size_t size) {
    size_t got = 0;
    return files->seek(file, position) && files->read(file, data, size, &got) && got == size;
}

static const char *next_string(const char **at, const char *end) {
    const char *text = *at;
    size_t length = strnlen(text, (size_t)(end - text));
    *at = text + length < end ? text + length + 1 : end;
    return text;
}

static void take(char *out, const char **at, const char *end) {
    const char *text = next_string(at, end);
    Name_Copy(out, NAME_ROOM, text, (size_t)(*at - text));
}

static bool find_record(const DockFiles *files, DockFile *file, const uint8_t key[KEY_SIZE], uint64_t *position) {
    uint8_t header[HEADER_SIZE], fan[8], entry[ENTRY_SIZE];
    if (!read_at(files, file, 0u, header, sizeof(header)) || memcmp(header, "NUNONAME", 8u) != 0 ||
        le(header + 8, 4) != NAMES_DB_VERSION) {
        return false;
    }
    uint32_t discs = le(header + 12, 4);
    uint32_t bucket = (uint32_t)key[0] << 8 | key[1];
    if (!read_at(files, file, HEADER_SIZE + 4u * (uint64_t)bucket, fan, sizeof(fan))) {
        return false;
    }
    uint32_t low = le(fan, 4), high = le(fan + 4, 4);
    if (high > discs) {
        return false;
    }
    while (low < high) {
        uint32_t middle = low + (high - low) / 2u;
        if (!read_at(files, file, HEADER_SIZE + FAN_SIZE + (uint64_t)middle * ENTRY_SIZE, entry, sizeof(entry))) {
            return false;
        }
        int order = memcmp(entry, key, KEY_SIZE);
        if (order == 0) {
            *position = le(entry + 10, 4) | (uint64_t)le(entry + 14, 2) << 32;
            return true;
        }
        if (order < 0) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    return false;
}

static bool read_record(const DockFiles *files, DockFile *file, uint64_t position, const Toc *toc, Album *album) {
    static uint8_t record[RECORD_MAX];
    if (!read_at(files, file, position, record, 8u)) {
        return false;
    }
    uint32_t size = le(record, 2);
    unsigned tracks = record[6];
    /* The database counts only the tracks that people listen to. */
    if (size < 8u || size > sizeof(record) || tracks == 0u || !read_at(files, file, position, record, size)) {
        return false;
    }
    memset(album, 0, sizeof(*album));
    album->source = NAMES_DATABASE;
    album->year = (uint16_t)le(record + 2, 2);
    album->disc = record[4];
    album->discs = record[5];
    bool artists = (record[7] & 1u) != 0u;

    const char *at = (const char *)record + 8, *end = (const char *)record + size;
    take(album->artist, &at, end);
    take(album->title, &at, end);
    take(album->genre, &at, end);
    for (unsigned i = 0; tracks > 0u && i < toc->count; i++) {
        if (toc->track[i].data) {
            continue;
        }
        take(album->track[i].title, &at, end);
        if (artists) {
            take(album->track[i].artist, &at, end);
        }
        tracks--;
    }
    return true;
}

bool NamesDb_Find(const DockFiles *files, const DiscIds *ids, const Toc *toc, Album *album) {
    DockFile *file = files->open(files->context, NAMES_DB_PATH, false);
    if (!file) {
        return false;
    }
    uint64_t position;
    bool found = find_record(files, file, ids->sha1, &position) && read_record(files, file, position, toc, album);
    (void)files->close(file);
    return found;
}
