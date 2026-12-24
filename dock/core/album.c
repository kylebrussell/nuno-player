#include "album.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>

static size_t character_size(unsigned char first) {
    return first < 0x80u ? 1u : first >= 0xF0u ? 4u : first >= 0xE0u ? 3u : first >= 0xC0u ? 2u : 0u;
}

void Name_Copy(char *out, size_t room, const char *in, size_t size) {
    size_t n = 0;
    for (size_t i = 0; i < size && in[i] != '\0';) {
        size_t length = character_size((unsigned char)in[i]);
        bool whole = length > 0u && i + length <= size;
        for (size_t k = 1; whole && k < length; k++) {
            whole = ((unsigned char)in[i + k] & 0xC0u) == 0x80u;
        }
        if (!whole) {
            i++; /* a stray byte */
            continue;
        }
        if (n + length >= room) {
            break;
        }
        if (length > 1u || ((unsigned char)in[i] >= 0x20u && in[i] != 0x7F)) {
            memcpy(out + n, in + i, length);
            n += length;
        }
        i += length;
    }
    while (n > 0u && out[n - 1u] == ' ') {
        n--;
    }
    out[n] = '\0';
}

/* --- CD-Text ---------------------------------------------------------- */

#define PACK_SIZE   18u
#define PACK_TITLE  0x80u
#define PACK_ARTIST 0x81u

static bool pack_is_sound(const uint8_t *pack) {
    uint16_t crc = 0;
    for (unsigned i = 0; i < 16u; i++) {
        crc ^= (uint16_t)(pack[i] << 8);
        for (unsigned bit = 0; bit < 8u; bit++) {
            crc = (uint16_t)(crc << 1 ^ (crc & 0x8000u ? 0x1021u : 0u));
        }
    }
    uint16_t stored = (uint16_t)(pack[16] << 8 | pack[17]);
    return stored == (uint16_t)~crc || stored == 0u; /* some drives blank it */
}

static void take_name(Album *album, const Toc *toc, unsigned type, unsigned track, const char *latin, size_t size) {
    static char previous[2][NAME_ROOM]; /* a lone tab repeats the name before it */
    char name[2u * NAME_ROOM];
    size_t n = 0;
    for (size_t i = 0; i < size && n + 2u < sizeof(name); i++) {
        unsigned char c = (unsigned char)latin[i];
        if (c < 0x80u) {
            name[n++] = (char)c;
        } else {
            name[n++] = (char)(0xC0u | c >> 6);
            name[n++] = (char)(0x80u | (c & 0x3Fu));
        }
    }
    char *kept = previous[type - PACK_TITLE];
    if (!(size == 1u && latin[0] == '\t')) {
        Name_Copy(kept, NAME_ROOM, name, n);
    }
    if (track == 0u) {
        strcpy(type == PACK_TITLE ? album->title : album->artist, kept);
    } else if (track >= toc->first && track < (unsigned)toc->first + toc->count) {
        unsigned i = track - toc->first;
        strcpy(type == PACK_TITLE ? album->track[i].title : album->track[i].artist, kept);
    }
}

bool Album_FromCdText(Album *album, const Toc *toc, const uint8_t *text, size_t size) {
    memset(album, 0, sizeof(*album));
    for (unsigned type = PACK_TITLE; type <= PACK_ARTIST; type++) {
        char name[NAME_ROOM];
        size_t n = 0;
        unsigned track = 0;
        bool started = false;
        for (size_t at = 4u; at + PACK_SIZE <= size; at += PACK_SIZE) {
            const uint8_t *pack = text + at;
            /* Only the first language, and only one byte to a letter. */
            if (pack[0] != type || (pack[3] & 0xF0u) != 0u || !pack_is_sound(pack)) {
                continue;
            }
            if (!started || (n == 0u && (pack[1] & 0x7Fu) > track)) {
                track = pack[1] & 0x7Fu;
                started = true;
            }
            for (unsigned i = 0; i < 12u; i++) {
                if (pack[4u + i] != 0u) {
                    if (n < sizeof(name)) {
                        name[n++] = (char)pack[4u + i];
                    }
                } else {
                    if (n > 0u) {
                        take_name(album, toc, type, track, name, n);
                    }
                    n = 0;
                    track++;
                }
            }
        }
    }
    bool named = album->title[0] != '\0';
    for (unsigned i = 0; i < toc->count; i++) {
        named = named || album->track[i].title[0] != '\0';
        if (strcmp(album->track[i].artist, album->artist) == 0) {
            album->track[i].artist[0] = '\0';
        }
    }
    album->source = named ? NAMES_CD_TEXT : NAMES_NONE;
    return named;
}

void Album_FromNothing(Album *album, const Toc *toc, const DiscIds *ids) {
    memset(album, 0, sizeof(*album));
    snprintf(album->title, sizeof(album->title), "Unknown Disc %08X", (unsigned)ids->freedb);
    Album_Complete(album, toc);
}

void Album_Complete(Album *album, const Toc *toc) {
    if (album->title[0] == '\0') {
        strcpy(album->title, "Unknown Album");
    }
    if (album->artist[0] == '\0') {
        strcpy(album->artist, "Unknown Artist");
    }
    for (unsigned i = 0; i < toc->count; i++) {
        if (album->track[i].title[0] == '\0') {
            snprintf(album->track[i].title, NAME_ROOM, "Track %u", toc->track[i].number);
        }
    }
}

/* --- File names ------------------------------------------------------- */

/* Appends one part of a path without the characters that FAT and Windows refuse. */
static void append_part(char *out, size_t limit, const char *name) {
    size_t begin = strlen(out), n = begin;
    for (const char *p = name; *p != '\0';) {
        size_t length = character_size((unsigned char)*p);
        if (n + length > begin + limit || n + length >= PATH_ROOM) {
            break;
        }
        if (length > 1u) {
            memcpy(out + n, p, length);
            n += length;
        } else if (strchr("/\\|", *p)) {
            out[n++] = '-';
        } else if (*p == ':') {
            out[n++] = p[1] == ' ' ? ' ' : '-';
            if (p[1] == ' ' && n < begin + limit) {
                out[n++] = '-';
            }
        } else if (*p == '"') {
            out[n++] = '\'';
        } else if (!strchr("?*<>", *p)) {
            out[n++] = *p;
        }
        p += length;
    }
    /* FAT drops dots and spaces at the end, and a dot in front hides the folder. */
    while (n > begin && (out[n - 1u] == '.' || out[n - 1u] == ' ')) {
        n--;
    }
    if (n > begin && out[begin] == '.') {
        out[begin] = '_';
    }
    out[n] = '\0';
    static const char *const devices[] = { "", "con", "prn", "aux", "nul" }; /* Windows cannot open these */
    for (unsigned i = 0; i < sizeof(devices) / sizeof(devices[0]); i++) {
        if (strcasecmp(out + begin, devices[i]) == 0) {
            strcat(out, "_");
            break;
        }
    }
}

void Album_Folder(const Album *album, unsigned copy, char out[PATH_ROOM]) {
    strcpy(out, "/Music/");
    append_part(out, 60u, album->artist);
    strcat(out, "/");
    append_part(out, 80u, album->title);
    if (album->discs > 1u && album->disc > 1u) {
        snprintf(out + strlen(out), PATH_ROOM - strlen(out), " (Disc %u)", album->disc);
    }
    if (copy > 1u) {
        snprintf(out + strlen(out), PATH_ROOM - strlen(out), " (%u)", copy);
    }
}

void Album_FileName(const Album *album, const Toc *toc, unsigned index, char out[PATH_ROOM]) {
    if (album->discs > 1u && album->disc > 0u) {
        snprintf(out, PATH_ROOM, "%u-%02u ", album->disc, toc->track[index].number);
    } else {
        snprintf(out, PATH_ROOM, "%02u ", toc->track[index].number);
    }
    append_part(out, 80u, album->track[index].title);
    strcat(out, ".flac");
}
