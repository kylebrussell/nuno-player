#include "ripper.h"

#include "names_db.h"
#include "offsets.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A disc is copied into a hidden folder that only the dock uses, and the finished album goes to
 * /Music in one step. So nothing in /Music is ever half-finished, and all of the hidden folder can
 * be deleted without losing music that is not on a CD. See "Copying" in dock/DESIGN.md. */

#define SPARE_BYTES   (4u * 1024u * 1024u)
#define SAME_NAME_MAX 99u
#define PLACES_MAX    9u    /* for one disc, if something keeps an earlier one from going */
#define PROGRESS      "progress.txt"
#define HIDDEN_ALBUM  "album"

/* --- Settings --------------------------------------------------------- */

void RipSettings_Default(RipSettings *settings) {
    *settings = (RipSettings){ .twice = true, .eject = true };
}

static bool read_text(const DockFiles *files, const char *path, char *text, size_t room) {
    DockFile *file = files->open(files->context, path, false);
    size_t got = 0;
    if (!file) {
        return false;
    }
    bool ok = files->read(file, text, room - 1u, &got);
    text[ok ? got : 0u] = '\0';
    (void)files->close(file);
    return ok;
}

void RipSettings_Load(RipSettings *settings, const DockFiles *files) {
    char text[1024], value[24], *rest = text;
    RipSettings_Default(settings);
    if (!read_text(files, SETTINGS_PATH, text, sizeof(text))) {
        return;
    }
    for (char *line; (line = strsep(&rest, "\r\n")) != NULL;) {
        if (sscanf(line, " check = %23s", value) == 1) {
            settings->twice = strcmp(value, "once") != 0;
        } else if (sscanf(line, " eject = %23s", value) == 1) {
            settings->eject = strcmp(value, "no") != 0;
        } else if (sscanf(line, " offset = %23s", value) == 1) {
            char *end;
            long offset = strtol(value, &end, 10);
            if (end != value && labs(offset) < 5000) {
                settings->offset_known = true;
                settings->offset = (int32_t)offset;
            }
        } else if (sscanf(line, " speed = %23s", value) == 1) {
            long speed = strtol(value, NULL, 10);
            settings->speed = speed > 0 && speed <= 52 ? (unsigned)speed : 0u;
        }
    }
}

/* --- Progress --------------------------------------------------------- */

static bool tell(Ripper *ripper) {
    RipStatus *status = &ripper->status;
    status->permille = ripper->work_total ? (uint16_t)(ripper->work_done * 1000u / ripper->work_total) : 0u;
    status->seconds_left = 0u;
    uint64_t left_ms = 0u;
    bool known = true;
    for (unsigned phase = 0; phase < 2u; phase++) {
        if (ripper->left_in[phase] > 0u) {
            known = known && ripper->phase_sectors[phase] > 10u * SECTORS_PER_SECOND;
            left_ms += known ? (uint64_t)ripper->left_in[phase] * ripper->phase_ms[phase] / ripper->phase_sectors[phase] : 0u;
        }
    }
    if (known && left_ms > 0u) {
        status->seconds_left = left_ms / 1000u < 0xFFFFu ? (uint16_t)(left_ms / 1000u + 1u) : 0xFFFFu;
    }
    return ripper->host->report(ripper->host->context, status);
}

static bool going_on(void *context, bool repairing) {
    Ripper *ripper = context;
    ripper->status.stage = repairing ? RIP_STAGE_REPAIRING : RIP_STAGE_COPYING;
    return tell(ripper);
}

static void begin_phase(Ripper *ripper, unsigned phase) {
    ripper->phase = phase;
    ripper->phase_started = ripper->host->now_ms(ripper->host->context);
}

static void end_phase(Ripper *ripper, uint32_t sectors) {
    ripper->phase_ms[ripper->phase] += ripper->host->now_ms(ripper->host->context) - ripper->phase_started;
    ripper->phase_sectors[ripper->phase] += sectors;
    ripper->left_in[ripper->phase] -= sectors;
    ripper->work_done += sectors;
}

/* --- What the card says about a disc ---------------------------------- */

/* Each start is a space, up to ten decimal digits and an optional data flag.
 * Leave room for "toc", the lead-out, newline and terminator when reading. */
#define TOC_STARTS_ROOM (TOC_MAX_TRACKS * 12u + 1u)
#define LOG_LINE_ROOM (TOC_STARTS_ROOM + 3u + 11u + 1u)
_Static_assert(LOG_LINE_ROOM >= PATH_ROOM + 240u, "Log reader must also fit a track line");

static bool put_line(const DockFiles *files, DockFile *file, const char *format, ...) __attribute__((format(printf, 3, 4)));
static bool put_line(const DockFiles *files, DockFile *file, const char *format, ...) {
    char line[PATH_ROOM + 240u];
    va_list values;
    va_start(values, format);
    int size = vsnprintf(line, sizeof(line) - 1u, format, values);
    va_end(values);
    if (size < 0 || (size_t)size >= sizeof(line) - 1u) {
        return false;
    }
    line[size] = '\n';
    return files->write(file, line, (size_t)size + 1u);
}

static const char *const SOURCES[] = { "none", "cd-text", "database", "user" };

static bool path_in(const char *folder, const Album *album, const Toc *toc, unsigned index, char path[PATH_ROOM]) {
    char name[PATH_ROOM];
    Album_FileName(album, toc, index, name);
    int n = snprintf(path, PATH_ROOM, "%s/%s", folder, name);
    return n > 0 && n < (int)PATH_ROOM;
}

static bool write_head(const DockFiles *files, DockFile *file, const char *kind, const DiscRecord *record) {
    const Toc *toc = &record->toc;
    const Album *album = &record->album;
    char starts[TOC_STARTS_ROOM];
    size_t n = 0;
    DiscIds ids;
    Toc_Identify(toc, &ids);
    for (unsigned i = 0; i < toc->count; i++) {
        n += (size_t)snprintf(starts + n, sizeof(starts) - n, " %u%s", (unsigned)toc->track[i].start, toc->track[i].data ? "d" : "");
    }
    return put_line(files, file, "%s 1", kind) &&
           put_line(files, file, "disc %s", ids.musicbrainz) &&
           put_line(files, file, "freedb %08x", (unsigned)ids.freedb) &&
           put_line(files, file, "accuraterip %03u-%08x-%08x-%08x", toc->audio_tracks, (unsigned)ids.accuraterip[0],
                    (unsigned)ids.accuraterip[1], (unsigned)ids.freedb) &&
           files->write(file, "toc", 3u) && files->write(file, starts, n) && put_line(files, file, " %u", (unsigned)toc->leadout) &&
           put_line(files, file, "first %u", toc->first) &&
           put_line(files, file, "drive %s", record->drive) &&
           put_line(files, file, "offset %s", record->offset) &&
           put_line(files, file, "check %s", record->check) &&
           put_line(files, file, "names %s", SOURCES[album->source]) &&
           put_line(files, file, "artist %s", album->artist) &&
           put_line(files, file, "album %s", album->title) &&
           (!album->year || put_line(files, file, "year %u", album->year)) &&
           (!album->genre[0] || put_line(files, file, "genre %s", album->genre)) &&
           (!album->disc || put_line(files, file, "discnumber %u %u", album->disc, album->discs));
}

static bool write_names(const DockFiles *files, DockFile *file, const DiscRecord *record, unsigned i, bool missing) {
    unsigned number = record->toc.track[i].number;
    const char *artist = record->album.track[i].artist, *title = record->album.track[i].title;
    return (!artist[0] || put_line(files, file, "performer %u %s", number, artist)) &&
           (missing ? put_line(files, file, "missing %u title %s", number, title) : put_line(files, file, "title %u %s", number, title));
}

/* `name` is a whole path for a song in /Music, and just the file's name for one in the hidden album. */
static bool write_track(const DockFiles *files, DockFile *file, const TocTrack *place, const RippedTrack *track, const char *name) {
    bool ok = put_line(files, file, "track %u sectors %u crc %08x md5 %s ar1 %08x ar2 %08x peak %u loud %d blocks %u reread %u doubtful %u lost %u file %s",
                       place->number, (unsigned)place->sectors, (unsigned)track->crc, track->sum, (unsigned)track->v1, (unsigned)track->v2,
                       track->peak, (int)lroundf(track->lufs * 100.0f), (unsigned)track->blocks, (unsigned)track->report.reread,
                       (unsigned)track->report.doubtful, (unsigned)track->report.lost, name);
    for (unsigned s = 0; s < track->report.spots && s < READER_SPOTS && ok; s++) {
        ok = put_line(files, file, "spot %u %u %u", place->number, (unsigned)track->report.spot[s].first, (unsigned)track->report.spot[s].count);
    }
    return ok;
}

/* As much of it as there is room for. */
static void take(char *out, size_t room, const char *text) {
    size_t length = strnlen(text, room - 1u);
    memcpy(out, text, length);
    out[length] = '\0';
}

static void read_name(Album *album, const Toc *toc, const char *line) {
    unsigned number, count;
    int name = 0;
    if (strncmp(line, "names ", 6u) == 0) {
        for (unsigned i = 0; i < sizeof(SOURCES) / sizeof(SOURCES[0]); i++) {
            if (strcmp(line + 6, SOURCES[i]) == 0) {
                album->source = (NamesSource)i;
            }
        }
    } else if (strncmp(line, "artist ", 7u) == 0) {
        Name_Copy(album->artist, NAME_ROOM, line + 7, NAME_ROOM);
    } else if (strncmp(line, "album ", 6u) == 0) {
        Name_Copy(album->title, NAME_ROOM, line + 6, NAME_ROOM);
    } else if (sscanf(line, "year %u", &number) == 1 && number <= 9999u) {
        album->year = (uint16_t)number;
    } else if (strncmp(line, "genre ", 6u) == 0) {
        Name_Copy(album->genre, NAME_ROOM, line + 6, NAME_ROOM);
    } else if (sscanf(line, "discnumber %u %u", &number, &count) == 2 && number > 0u && number <= count && count <= 99u) {
        album->disc = (uint8_t)number;
        album->discs = (uint8_t)count;
    } else if (sscanf(line, "performer %u%n", &number, &name) == 1 && line[name] == ' ') {
        unsigned i = number - toc->first;
        if (i < toc->count) {
            Name_Copy(album->track[i].artist, NAME_ROOM, line + name + 1, NAME_ROOM);
        }
    } else if (sscanf(line, "title %u%n", &number, &name) == 1 && line[name] == ' ') {
        unsigned i = number - toc->first;
        if (i < toc->count) {
            Name_Copy(album->track[i].title, NAME_ROOM, line + name + 1, NAME_ROOM);
        }
    }
}

typedef struct {
    DockFile *file;
    size_t held, used;
    bool ok, skip, damaged;
    char text[LOG_LINE_ROOM];
} LogReader;

static LogReader s_log; /* one at a time, and too big for the stack */

static bool open_log(const DockFiles *files, const char *path) {
    s_log.held = s_log.used = 0u;
    s_log.skip = s_log.damaged = false;
    s_log.ok = true;
    s_log.file = files->open(files->context, path, false);
    return s_log.file != NULL;
}

/* NULL after the last line, or if the card could not be read: then `ok` is false. A line that is
 * too long is not ours. Reading past it keeps one damaged spot from locking the disc out for good. */
static char *next_line(const DockFiles *files) {
    LogReader *log = &s_log;
    for (;;) {
        memmove(log->text, log->text + log->used, log->held - log->used);
        log->held -= log->used;
        log->used = 0u;
        char *end = memchr(log->text, '\n', log->held);
        if (end) {
            *end = '\0';
            log->used = (size_t)(end + 1 - log->text);
            for (const char *p = log->text; p < end; p++) { /* names never have these */
                log->damaged = log->damaged || (unsigned char)*p < 0x20u || (unsigned char)*p == 0xFFu;
            }
            if (!log->skip) return log->text;
            log->skip = false;
            continue;
        }
        if (log->held == sizeof(log->text)) {
            log->skip = log->damaged = true;
            log->held = 0u;
        }
        size_t got = 0;
        log->ok = files->read(log->file, log->text + log->held, sizeof(log->text) - log->held, &got);
        if (!log->ok || !got) return NULL;
        log->held += got;
    }
}

static void read_starts(Toc *toc, const char *text) {
    char *end;
    toc->count = 0u;
    for (;; text = end + (*end == 'd')) {
        unsigned long start = strtoul(text, &end, 10);
        if (end == text || (*end != '\0' && toc->count == TOC_MAX_TRACKS)) {
            toc->count = 0u; /* not a line of ours */
            return;
        }
        if (*end == '\0') {
            toc->leadout = (uint32_t)start;
            return;
        }
        toc->track[toc->count++] = (TocTrack){ .start = (uint32_t)start, .data = *end == 'd' };
    }
}

static RippedTrack *track_of(DiscRecord *record, unsigned number) {
    unsigned i = number - record->toc.first;
    return i < record->toc.count && !record->toc.track[i].data ? &record->track[i] : NULL;
}

/* Where it goes is decided after this. An earlier line about that is of no use, and may be half a line. */
static void forget_destination(DiscRecord *copy) {
    if (!copy->adding) copy->folder[0] = '\0';
    for (unsigned i = 0; i < copy->toc.count; i++) {
        if (!copy->track[i].kept) copy->track[i].path[0] = '\0';
    }
}

static void read_line(DiscRecord *record, const char *line, bool *measured) {
    unsigned number, sectors, crc, v1, v2, peak, blocks, reread, doubtful, lost, first, count;
    int loud, name = 0;
    char sum[AUDIO_SUM_ROOM], gain[10], level[9];
    RippedTrack *track;
    if (strcmp(line, "complete") == 0 || strcmp(line, "begin") == 0) {
        record->complete = true;
    } else if (strcmp(line, "fresh") == 0) {
        record->fresh = true;
    } else if (strncmp(line, "disc ", 5u) == 0) {
        take(record->id, sizeof(record->id), line + 5);
    } else if (strncmp(line, "toc ", 4u) == 0) {
        read_starts(&record->toc, line + 4);
    } else if (sscanf(line, "first %u", &number) == 1 && number <= TOC_MAX_TRACKS) {
        record->toc.first = (uint8_t)number;
        for (unsigned i = 0; i < record->toc.count; i++) {
            record->toc.track[i].number = (uint8_t)(number + i);
        }
        *measured = Toc_Measure(&record->toc);
    } else if (strncmp(line, "drive ", 6u) == 0) {
        take(record->drive, sizeof(record->drive), line + 6);
    } else if (strncmp(line, "offset ", 7u) == 0) {
        take(record->offset, sizeof(record->offset), line + 7);
    } else if (strncmp(line, "check ", 6u) == 0) {
        take(record->check, sizeof(record->check), line + 6);
    } else if (sscanf(line, "folder %n", &name), name > 0 && strlen(line + name) < PATH_ROOM) {
        strcpy(record->folder, line + name);
    } else if (sscanf(line, "to %n", &name), name > 0 && strlen(line + name) < PATH_ROOM) {
        strcpy(record->folder, line + name);
    } else if (sscanf(line, "adding %n", &name), name > 0 && strlen(line + name) < PATH_ROOM) {
        record->adding = true;
        strcpy(record->folder, line + name);
    } else if (sscanf(line, "gain %9[+0-9. dB-] %8[0-9.]", gain, level) == 2 ||
               (sscanf(line, "ready %9[+0-9. dB-] %8[0-9.] %x", gain, level, &crc) == 3)) {
        record->ready = line[0] == 'r';
        record->replaces = record->ready ? crc : 0u;
        if (record->ready) forget_destination(record);
        strcpy(record->gain, gain);
        strcpy(record->peak, level);
    } else if (sscanf(line, "song %u to %n", &number, &name) == 1 && name > 0) {
        if ((track = track_of(record, number)) != NULL && track->done && strlen(line + name) < PATH_ROOM) {
            strcpy(track->path, line + name);
        }
    } else if (sscanf(line, "missing %u title%n", &number, &name) == 1 && name > 0 && line[name] == ' ') {
        if ((track = track_of(record, number)) != NULL) {
            record->ready = false;
            *track = (RippedTrack){ .unread = true }; /* supersedes an earlier track line */
            Name_Copy(record->album.track[track - record->track].title, NAME_ROOM, line + name + 1, NAME_ROOM);
        }
    } else if (sscanf(line, "spot %u %u %u", &number, &first, &count) == 3) {
        if ((track = track_of(record, number)) != NULL && track->done && track->report.spots < READER_SPOTS) {
            track->report.spot[track->report.spots].first = first;
            track->report.spot[track->report.spots++].count = count;
        }
    } else if (sscanf(line, "track %u sectors %u crc %x md5 %32[0-9a-f] ar1 %x ar2 %x peak %u loud %d blocks %u reread %u doubtful %u lost %u file %n",
                      &number, &sectors, &crc, sum, &v1, &v2, &peak, &loud, &blocks, &reread, &doubtful, &lost, &name) == 12 && name > 0) {
        if ((track = track_of(record, number)) != NULL && strlen(line + name) < PATH_ROOM &&
            sectors == record->toc.track[track - record->track].sectors) {
            record->ready = false; /* a replacement still needs its album gain and a new ready line */
            *track = (RippedTrack){ .done = true, .crc = crc, .v1 = v1, .v2 = v2, .peak = (uint16_t)peak,
                                    .lufs = (float)loud / 100.0f, .blocks = blocks,
                                    .report = { .reread = reread, .doubtful = doubtful, .lost = lost } };
            strcpy(track->sum, sum);
            if (line[name] == '/') {
                track->kept = true;
                strcpy(track->path, line + name);
            }
        }
    } else {
        read_name(&record->album, &record->toc, line);
    }
}

typedef enum { READ_FAILED, READ_NOTHING, READ_DONE } ReadResult;

static ReadResult read_record(const DockFiles *files, const char *path, DiscRecord *record) {
    bool measured = false;
    memset(record, 0, sizeof(*record));
    if (!open_log(files, path)) {
        return files->look(files->context, path) == FILE_MISSING ? READ_NOTHING : READ_FAILED;
    }
    for (char *line; (line = next_line(files)) != NULL;) {
        record->crc = Crc32(record->crc, line, strlen(line) + 1u);
        read_line(record, line, &measured);
    }
    if (!files->close(s_log.file) || !s_log.ok) return READ_FAILED;
    DiscIds ids;
    record->damaged = s_log.damaged;
    record->complete = record->complete && measured && record->album.artist[0] && record->album.title[0];
    if (record->complete) {
        Toc_Identify(&record->toc, &ids);
        record->complete = strcmp(ids.musicbrainz, record->id) == 0;
        Album_Complete(&record->album, &record->toc);
    }
    return READ_DONE;
}

/* --- Places on the card ----------------------------------------------- */

static bool in_place(const Ripper *ripper, const char *name, char path[PATH_ROOM]) {
    int n = snprintf(path, PATH_ROOM, "%s/%s", ripper->place, name);
    return n > 0 && n < (int)PATH_ROOM;
}

static bool hidden_song(const Ripper *ripper, unsigned i, char path[PATH_ROOM]) {
    char album[PATH_ROOM];
    return in_place(ripper, HIDDEN_ALBUM, album) && path_in(album, &ripper->copy.album, &ripper->copy.toc, i, path);
}

static void folder_of(const char *path, char folder[PATH_ROOM]) {
    snprintf(folder, PATH_ROOM, "%s", path);
    char *slash = strrchr(folder, '/');
    if (slash) *slash = '\0';
}

/* An album's folder and then its artist's, but each only goes if it is empty. */
static void remove_if_empty(const DockFiles *files, const char *folder) {
    char path[PATH_ROOM];
    snprintf(path, sizeof(path), "%s", folder);
    for (unsigned level = 0; level < 2u && strncmp(path, "/Music/", 7u) == 0; level++) {
        files->remove_folder(files->context, path);
        *strrchr(path, '/') = '\0';
    }
}

/* What is in a folder, one level deep. False if something is left. */
static bool empty_folder(const DockFiles *files, const char *folder) {
    static char name[256];
    char path[PATH_ROOM];
    for (;;) {
        FileStatus status = files->list(files->context, folder, 0u, name, sizeof(name));
        if (status != FILE_PRESENT) return status == FILE_MISSING;
        int n = snprintf(path, sizeof(path), "%s/%s", folder, name);
        if (n < 0 || n >= (int)sizeof(path)) return false;
        files->remove(files->context, path);
        if (files->look(files->context, path) != FILE_MISSING) return false;
    }
}

/* An unfinished copy, or what is left of one. Any move out of it has to be settled before. Without its
 * progress the rest is of no use to anybody, so if this is cut short, the next copy clears it away. */
static bool throw_away(const Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    char path[PATH_ROOM];
    if (!in_place(ripper, PROGRESS, path)) return false;
    files->remove(files->context, path);
    if (files->look(files->context, path) != FILE_MISSING || !in_place(ripper, HIDDEN_ALBUM, path) ||
        !empty_folder(files, path) || !empty_folder(files, ripper->place)) return false;
    files->remove_folder(files->context, ripper->place);
    return files->look(files->context, ripper->place) == FILE_MISSING;
}

/* --- A copy that is not finished -------------------------------------- */

/* If the card was unplugged during a move, the same data can have two names, and to remove one would
 * lose it. Finish that first. `gone` if there is nothing at `from`, now or before. */
static bool settle_move(const DockFiles *files, const char *from, const char *to, bool *gone) {
    FileStatus here = files->look(files->context, from), there = files->look(files->context, to);
    *gone = here == FILE_MISSING;
    if (here != FILE_PRESENT || there != FILE_PRESENT) return here != FILE_UNKNOWN && there != FILE_UNKNOWN;
    FileRelation relation = files->compare(files->context, from, to);
    if (relation == FILES_SAME) *gone = files->move(files->context, from, to) == MOVE_DONE;
    return relation == FILES_DISTINCT || *gone;
}

/* Counts only the songs that are there and whole. False if the card failed. */
static bool check_songs(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    DiscRecord *copy = &ripper->copy;
    char path[PATH_ROOM], sum[AUDIO_SUM_ROOM];
    bool moved = false;
    if (!copy->adding && copy->folder[0] &&
        (!in_place(ripper, HIDDEN_ALBUM, path) || !settle_move(files, path, copy->folder, &moved))) return false;
    for (unsigned i = 0; i < copy->toc.count; i++) {
        RippedTrack *track = &copy->track[i];
        if (!track->done || track->kept || moved) continue;
        bool gone = false;
        if (!hidden_song(ripper, i, path) || (track->path[0] && !settle_move(files, path, track->path, &gone))) return false;
        if (gone) continue; /* it is where it was going */
        TrackMatch match = FlacWriter_AudioSum(files, path, sum);
        if (match == TRACK_ERROR) return false;
        if (match == TRACK_OTHER || strcmp(sum, track->sum) != 0) {
            memset(track, 0, sizeof(*track));
            copy->ready = false;
        }
    }
    return true;
}

typedef enum {
    COPY_FAILED,           /* the card did not answer */
    COPY_NOTHING,          /* it never got as far as a song, or was about to be deleted */
    COPY_STRANGE,          /* damaged: better leave that alone, as it may be half-way to /Music */
    COPY_THERE,
} CopyState;

static CopyState load_copy(Ripper *ripper, const char *name) {
    char path[PATH_ROOM];
    snprintf(ripper->place, sizeof(ripper->place), COPY_FOLDER "/%s", name);
    if (!in_place(ripper, PROGRESS, path)) return COPY_STRANGE;
    ReadResult result = read_record(&ripper->host->files, path, &ripper->copy);
    if (result == READ_FAILED) return COPY_FAILED;
    /* A ready marker proves that a move may have started even if the header is damaged. */
    if (ripper->copy.damaged || (ripper->copy.ready && !ripper->copy.complete)) return COPY_STRANGE;
    if (result == READ_NOTHING || !ripper->copy.complete) return COPY_NOTHING;
    if (strncmp(name, ripper->copy.id, DISC_ID_LENGTH) != 0) return COPY_STRANGE;
    return check_songs(ripper) ? COPY_THERE : COPY_FAILED;
}

/* An interrupted line can look valid, e.g. "to /Music/Some". Cross it out before adding
 * a newline, in case the next write is interrupted too. The complete lines never change. */
static bool end_partial_line(const DockFiles *files, DockFile *file, uint64_t end) {
    size_t length = end < sizeof(s_log.text) ? (size_t)end : sizeof(s_log.text), got;
    if (!files->seek(file, end - length) || !files->read(file, s_log.text, length, &got) || got != length) return false;
    size_t start = length;
    while (start && s_log.text[start - 1u] != '\n') start--;
    return start && files->seek(file, end - length + start) && files->write(file, "#", 1u) &&
           files->seek(file, end) && files->write(file, "\n", 1u);
}

/* Adds lines to its progress. If the card filled up, the last one there can be half a line. */
static DockFile *add_progress(const Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    char path[PATH_ROOM], last = '\0';
    size_t got = 0;
    DockFile *file = in_place(ripper, PROGRESS, path) ? files->edit(files->context, path) : NULL;
    if (!file) return NULL;
    uint64_t end = files->size(file);
    if (end > 0u && files->seek(file, end - 1u) && files->read(file, &last, 1u, &got) && got == 1u &&
        (last == '\n' ? files->seek(file, end) : end_partial_line(files, file, end))) return file;
    (void)files->close(file);
    return NULL;
}

/* --- From there to /Music --------------------------------------------- */

typedef enum { FINISH_FAILED, FINISH_GONE, FINISH_DONE } FinishResult;

#define WHOLE_ALBUM TOC_MAX_TRACKS

/* Where the album could go, or a song that it lacked. */
static bool candidate(const Ripper *ripper, unsigned i, unsigned number, char to[PATH_ROOM]) {
    const DiscRecord *copy = &ripper->copy;
    char folder[PATH_ROOM];
    Album_Folder(&copy->album, number, i == WHOLE_ALBUM ? to : folder);
    return i == WHOLE_ALBUM || path_in(number > 1u ? folder : copy->folder, &copy->album, &copy->toc, i, to);
}

/* Moves the album, or one song, to the first name that nothing else has. The progress says which
 * before that happens. `to` is what it said earlier, or empty. */
static FinishResult move_out(const Ripper *ripper, unsigned i, char to[PATH_ROOM]) {
    const DockFiles *files = &ripper->host->files;
    char from[PATH_ROOM];
    if (!(i == WHOLE_ALBUM ? in_place(ripper, HIDDEN_ALBUM, from) : hidden_song(ripper, i, from))) return FINISH_FAILED;
    for (unsigned number = 1; number <= SAME_NAME_MAX;) {
        if (!to[0]) {
            if (!candidate(ripper, i, number, to)) return FINISH_FAILED;
            if (i == WHOLE_ALBUM) files->remove_folder(files->context, to); /* only if there is nothing in it */
            FileStatus status = files->look(files->context, to);
            if (status == FILE_UNKNOWN) return FINISH_FAILED;
            if (status == FILE_PRESENT) {
                to[0] = '\0';
                number++;
                continue;
            }
            DockFile *file = add_progress(ripper);
            bool ok = file && (i == WHOLE_ALBUM ? put_line(files, file, "to %s", to)
                                                : put_line(files, file, "song %u to %s", ripper->copy.toc.track[i].number, to));
            if (!file || !files->close(file) || !ok) return FINISH_FAILED;
        }
        if (files->look(files->context, from) == FILE_PRESENT && !Files_MakeWayFor(files, to)) return FINISH_FAILED;
        MoveResult result = files->move(files->context, from, to);
        if (result != MOVE_TAKEN) return result == MOVE_DONE ? FINISH_DONE : result == MOVE_GONE ? FINISH_GONE : FINISH_FAILED;
        to[0] = '\0'; /* somebody was quicker */
    }
    return FINISH_FAILED;
}

/* As in the player (src/core/ui/artwork.c) and dock/tools/disc_card.py. */
static const char *const COVERS[] = { "cover.jpg", "folder.jpg", "front.jpg", "album.jpg", "cover.png", "folder.png" };

typedef enum { TEXT_FAILED, TEXT_SAME, TEXT_DIFFERENT } TextResult;

static TextResult same_contents(Ripper *ripper, const char *a, const char *b) {
    const DockFiles *files = &ripper->host->files;
    const size_t half = sizeof(ripper->writer.buffer) / 2u;
    uint8_t *data = ripper->writer.buffer;
    DockFile *one = files->open(files->context, a, false), *two = files->open(files->context, b, false);
    TextResult result = one && two ? TEXT_SAME : TEXT_FAILED;
    for (size_t got = 1u, other; result == TEXT_SAME && got > 0u;) {
        if (!files->read(one, data, half, &got) || !files->read(two, data + half, half, &other)) result = TEXT_FAILED;
        else if (got != other || memcmp(data, data + half, got) != 0) result = TEXT_DIFFERENT;
    }
    if (one && !files->close(one)) result = TEXT_FAILED;
    if (two && !files->close(two)) result = TEXT_FAILED;
    return result;
}

/* The new album has the same cover. So the old one can go, if nothing else is left there. */
static void remove_old_cover(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    char name[16], more[16], old[PATH_ROOM], fresh[PATH_ROOM];
    if (files->list(files->context, ripper->log.folder, 0u, name, sizeof(name)) != FILE_PRESENT ||
        files->list(files->context, ripper->log.folder, 1u, more, sizeof(more)) != FILE_MISSING) return;
    for (unsigned i = 0; i < sizeof(COVERS) / sizeof(COVERS[0]); i++) {
        if (strcasecmp(name, COVERS[i]) == 0 &&
            snprintf(old, sizeof(old), "%s/%s", ripper->log.folder, name) < (int)sizeof(old) &&
            snprintf(fresh, sizeof(fresh), "%s/%s", ripper->copy.folder, name) < (int)sizeof(fresh) &&
            files->compare(files->context, old, fresh) == FILES_DISTINCT && same_contents(ripper, old, fresh) == TEXT_SAME) {
            files->remove(files->context, old);
        }
    }
}

typedef enum { OLD_LEFT, OLD_GONE, OLD_STAYS } OldSong;

/* Only if it is still the same recording, and if its successor is in place. */
static OldSong remove_old_song(Ripper *ripper, const RippedTrack *old, const RippedTrack *fresh) {
    const DockFiles *files = &ripper->host->files;
    char folder[PATH_ROOM], sum[AUDIO_SUM_ROOM];
    TrackMatch match = FlacWriter_AudioSum(files, old->path, sum);
    if (match == TRACK_ERROR) return OLD_LEFT;
    if (match == TRACK_OTHER || strcmp(sum, old->sum) != 0) return OLD_STAYS;
    folder_of(old->path, folder);
    FileRelation relation = files->compare(files->context, folder, ripper->copy.folder);
    if (relation != FILES_DISTINCT) return relation == FILES_SAME ? OLD_STAYS : OLD_LEFT; /* that is the new album */
    match = FlacWriter_AudioSum(files, fresh->path, sum);
    if (match != TRACK_MATCH || strcmp(sum, fresh->sum) != 0) return match == TRACK_ERROR ? OLD_LEFT : OLD_STAYS;
    files->remove(files->context, old->path);
    return files->look(files->context, old->path) == FILE_MISSING ? OLD_GONE : OLD_LEFT;
}

/* The songs that the last log names. False if one of them has to go, but doesn't. */
static bool remove_old_album(Ripper *ripper) {
    char folder[PATH_ROOM];
    bool ok = true;
    for (unsigned i = 0; i < ripper->log.toc.count; i++) {
        const RippedTrack *old = &ripper->log.track[i], *fresh = &ripper->copy.track[i];
        if (old->done && fresh->done && remove_old_song(ripper, old, fresh) == OLD_LEFT) ok = false;
    }
    if (!ok) return false;
    remove_old_cover(ripper);
    for (unsigned i = 0; i < ripper->log.toc.count; i++) {
        folder_of(ripper->log.track[i].path, folder);
        if (folder[0]) remove_if_empty(&ripper->host->files, folder);
    }
    return true;
}

static void log_path(const char *id, char out[PATH_ROOM]) {
    snprintf(out, PATH_ROOM, LOG_FOLDER "/%s.txt", id);
}

/* Each song has a line, "track" if it is there and "missing" if it could not be read. A log that is
 * cut short lacks its last line, and is then written again. */
static bool write_log(const Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    const DiscRecord *copy = &ripper->copy;
    char path[PATH_ROOM];
    log_path(copy->id, path);
    DockFile *file = Files_MakeWayFor(files, path) ? files->open(files->context, path, true) : NULL;
    if (!file) return false;
    bool ok = write_head(files, file, "nuno-rip", copy) && put_line(files, file, "folder %s", copy->folder) &&
              put_line(files, file, "gain %s %s", copy->gain, copy->peak);
    for (unsigned i = 0; i < copy->toc.count && ok; i++) {
        const RippedTrack *track = &copy->track[i];
        ok = copy->toc.track[i].data ||
             (write_names(files, file, copy, i, !track->done) &&
              (!track->done || write_track(files, file, &copy->toc.track[i], track, track->path)));
    }
    ok = ok && put_line(files, file, "complete");
    return files->close(file) && ok;
}

static ReadResult read_log(Ripper *ripper, const char *id) {
    char path[PATH_ROOM];
    log_path(id, path);
    ReadResult result = read_record(&ripper->host->files, path, &ripper->log);
    DiscRecord *log = &ripper->log;
    log->complete = log->complete && !log->damaged && strncmp(log->folder, "/Music/", 7u) == 0;
    for (unsigned i = 0; i < log->toc.count; i++) { /* without a song's line, its file could be anybody's */
        const RippedTrack *track = &log->track[i];
        log->complete = log->complete && (log->toc.track[i].data || track->unread ||
                                          (track->done && strncmp(track->path, "/Music/", 7u) == 0));
    }
    log->complete = log->complete && strcmp(log->id, id) == 0;
    return result;
}

/* Takes a copy that is ready the rest of the way, from wherever it was cut short. The disc need not be there. */
static FinishResult finish(Ripper *ripper) {
    DiscRecord *copy = &ripper->copy;
    if (read_log(ripper, copy->id) == READ_FAILED) return FINISH_FAILED;
    FinishResult moved = copy->adding ? FINISH_DONE : move_out(ripper, WHOLE_ALBUM, copy->folder);
    for (unsigned i = 0; i < copy->toc.count && moved == FINISH_DONE; i++) {
        RippedTrack *track = &copy->track[i];
        if (!track->done || track->kept) continue;
        if (!copy->adding) {
            if (!path_in(copy->folder, &copy->album, &copy->toc, i, track->path)) moved = FINISH_FAILED;
        } else if ((moved = move_out(ripper, i, track->path)) == FINISH_GONE) { /* deleted since then */
            track->done = false;
            moved = FINISH_DONE;
        }
    }
    if (moved == FINISH_FAILED) return FINISH_FAILED;
    /* A log other than the one that was there means this has been done, or that a newer copy was quicker. */
    if (moved == FINISH_DONE && (!ripper->log.complete || ripper->log.crc == copy->replaces) &&
        ((ripper->log.complete && copy->fresh && !remove_old_album(ripper)) || !write_log(ripper))) return FINISH_FAILED;
    (void)throw_away(ripper); /* if some of that is left, it is found again next time */
    return moved;
}

/* Finishes whatever is ready, and clears away what is of no use. What fails with another disc must not
 * hold this one up. `ours` gets the name of this disc's unfinished copy. */
static bool put_in_order(Ripper *ripper, bool again, char ours[PATH_ROOM], bool *finished) {
    const DockFiles *files = &ripper->host->files;
    static char name[256];
    ours[0] = '\0';
    for (unsigned index = 0;;) {
        FileStatus status = files->list(files->context, COPY_FOLDER, index, name, sizeof(name));
        if (status != FILE_PRESENT) return status == FILE_MISSING;
        bool same_disc = strncmp(name, ripper->ids.musicbrainz, DISC_ID_LENGTH) == 0;
        CopyState state = load_copy(ripper, name);
        if (state == COPY_FAILED && same_disc && !again) return false;
        if (state == COPY_THERE && ripper->copy.ready) {
            FinishResult result = finish(ripper);
            if (result == FINISH_FAILED && same_disc) return false;
            *finished = *finished || (result == FINISH_DONE && same_disc);
        } else if (state == COPY_NOTHING) {
            (void)throw_away(ripper);
        } else if (state == COPY_THERE && same_disc && strcmp(name, ours) > 0) {
            strcpy(ours, name); /* the newest, if an older one can't be deleted */
        }
        index += files->look(files->context, ripper->place) != FILE_MISSING;
    }
}

/* --- What is there already -------------------------------------------- */

/* Which songs the album in the log still has. Tags can change, and so can the sound's checksum if
 * somebody packs it again, but hardly both. */
static bool look_at_album(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    DiscRecord *log = &ripper->log;
    char path[PATH_ROOM], sum[AUDIO_SUM_ROOM];
    for (unsigned i = 0; i < log->toc.count; i++) {
        RippedTrack *track = &log->track[i];
        const unsigned number = log->toc.track[i].number;
        if (log->toc.track[i].data) continue;
        if (track->done) {
            TrackMatch match = FlacWriter_CheckTrack(files, track->path, log->id, number);
            if (match == TRACK_OTHER && (match = FlacWriter_AudioSum(files, track->path, sum)) == TRACK_MATCH &&
                strcmp(sum, track->sum) != 0) match = TRACK_OTHER;
            if (match == TRACK_ERROR) return false;
            track->here = match == TRACK_MATCH;
        }
        if (!track->here) {
            if (!path_in(log->folder, &log->album, &log->toc, i, path)) continue;
            TrackMatch match = FlacWriter_CheckTrack(files, path, log->id, number);
            if (match == TRACK_ERROR) return false;
            track->theirs = match == TRACK_MATCH;
        }
    }
    return true;
}

/* Somebody can put the whole album there themselves, from another player for example. */
static TrackMatch look_for_album(const Ripper *ripper, const Album *names) {
    const DockFiles *files = &ripper->host->files;
    char folder[PATH_ROOM], path[PATH_ROOM];
    Album_Folder(names, 1u, folder);
    folder_of(folder, path);
    FileStatus artist = files->look(files->context, path);
    if (artist != FILE_PRESENT) return artist == FILE_MISSING ? TRACK_OTHER : TRACK_ERROR;
    for (unsigned number = 1; number <= SAME_NAME_MAX; number++) {
        Album_Folder(names, number, folder);
        FileStatus status = files->look(files->context, folder);
        if (status == FILE_UNKNOWN) return TRACK_ERROR;
        if (status == FILE_MISSING) continue; /* a later numbered folder can outlive this one */
        TrackMatch match = TRACK_MATCH;
        for (unsigned i = 0; i < ripper->toc.count && match == TRACK_MATCH; i++) {
            if (ripper->toc.track[i].data) continue;
            match = path_in(folder, names, &ripper->toc, i, path)
                        ? FlacWriter_CheckTrack(files, path, ripper->ids.musicbrainz, ripper->toc.track[i].number) : TRACK_OTHER;
        }
        if (match != TRACK_OTHER) return match;
    }
    return TRACK_OTHER;
}

static bool same_names(const Album *a, const Album *b, unsigned count) {
    bool same = strcmp(a->artist, b->artist) == 0 && strcmp(a->title, b->title) == 0 && strcmp(a->genre, b->genre) == 0 &&
                a->year == b->year && a->disc == b->disc && a->discs == b->discs;
    for (unsigned i = 0; i < count && same; i++) {
        same = strcmp(a->track[i].title, b->track[i].title) == 0 && strcmp(a->track[i].artist, b->track[i].artist) == 0;
    }
    return same;
}

/* --- One track -------------------------------------------------------- */

typedef struct {
    const char *line[FLAC_WRITER_TAGS + 1u];
    unsigned count;
    char room[FLAC_WRITER_TAGS][NAME_ROOM + 40u];
} Tags;

static void add_tag(Tags *tags, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void add_tag(Tags *tags, const char *format, ...) {
    va_list values;
    if (tags->count == FLAC_WRITER_TAGS) {
        return;
    }
    va_start(values, format);
    vsnprintf(tags->room[tags->count], sizeof(tags->room[0]), format, values);
    va_end(values);
    tags->line[tags->count] = tags->room[tags->count];
    tags->line[++tags->count] = NULL;
}

static const char *const *tags_for(const Ripper *ripper, unsigned index) {
    static Tags tags;
    const Album *album = &ripper->copy.album;
    const char *artist = album->track[index].artist[0] ? album->track[index].artist : album->artist;
    tags.count = 0;
    add_tag(&tags, "TITLE=%s", album->track[index].title);
    add_tag(&tags, "ARTIST=%s", artist);
    add_tag(&tags, "ALBUM=%s", album->title);
    add_tag(&tags, "ALBUMARTIST=%s", album->artist);
    add_tag(&tags, "TRACKNUMBER=%u", ripper->toc.track[index].number);
    add_tag(&tags, "TRACKTOTAL=%u", ripper->status.tracks);
    if (album->discs > 1u && album->disc > 0u) {
        add_tag(&tags, "DISCNUMBER=%u", album->disc);
        add_tag(&tags, "DISCTOTAL=%u", album->discs);
    }
    if (album->year) {
        add_tag(&tags, "DATE=%u", album->year);
    }
    if (album->genre[0]) {
        add_tag(&tags, "GENRE=%s", album->genre);
    }
    /* Filled in once they are known. */
    add_tag(&tags, "REPLAYGAIN_TRACK_GAIN=+00.00 dB");
    add_tag(&tags, "REPLAYGAIN_TRACK_PEAK=0.000000");
    add_tag(&tags, "REPLAYGAIN_ALBUM_GAIN=+00.00 dB");
    add_tag(&tags, "REPLAYGAIN_ALBUM_PEAK=0.000000");
    add_tag(&tags, "MUSICBRAINZ_DISCID=%s", ripper->ids.musicbrainz);
    if (ripper->toc.track[index].pre_emphasis) {
        add_tag(&tags, "PRE_EMPHASIS=1");
    }
    return tags.line;
}

static bool patch_gain(const DockFiles *files, const char *path, const char *scope, const char *gain, const char *level) {
    char name[2][32];
    snprintf(name[0], sizeof(name[0]), "REPLAYGAIN_%s_GAIN", scope);
    snprintf(name[1], sizeof(name[1]), "REPLAYGAIN_%s_PEAK", scope);
    return FlacWriter_PatchTag(files, path, name[0], gain) && FlacWriter_PatchTag(files, path, name[1], level);
}

static RipResult why_card_failed(const Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    uint64_t available;
    return files->free_bytes(files->context, &available) && available < SPARE_BYTES ? RIP_CARD_FULL : RIP_CARD_FAILED;
}

static RipResult why_reading_stopped(const Ripper *ripper) {
    if (ripper->reader.dead || ripper->reader.trouble == MMC_REFUSED) {
        return RIP_UNREADABLE;
    }
    return ripper->reader.trouble == MMC_GONE ? RIP_DRIVE_GONE : RIP_STOPPED;
}

static bool edge_track(const Toc *toc, unsigned index, bool last) {
    for (unsigned i = last ? index + 1u : 0u; i < (last ? toc->count : index); i++) {
        if (!toc->track[i].data) {
            return false;
        }
    }
    return true;
}

/* Reads part of a track twice, and encodes it the second time. */
static RipResult copy_window(Ripper *ripper, uint32_t start, uint32_t sectors, RippedTrack *track, AccurateRipSum *sum) {
    static int16_t stereo[READER_CHUNK * SECTOR_SAMPLES * 2u];
    if (ripper->settings.twice) {
        begin_phase(ripper, 0u);
        if (!Reader_Survey(&ripper->reader, start, sectors)) {
            return why_reading_stopped(ripper);
        }
        end_phase(ripper, sectors);
    }
    begin_phase(ripper, 1u);
    if (!Reader_Begin(&ripper->reader, start)) {
        return why_reading_stopped(ripper);
    }
    for (uint32_t at = 0; at < sectors; at += READER_CHUNK) {
        uint32_t count = sectors - at < READER_CHUNK ? sectors - at : READER_CHUNK;
        uint32_t samples = count * SECTOR_SAMPLES;
        if (!Reader_Next(&ripper->reader, start, at, count, ripper->pcm)) {
            return why_reading_stopped(ripper);
        }
        track->crc = Crc32(track->crc, ripper->pcm, count * SECTOR_BYTES);
        AccurateRip_Add(sum, ripper->pcm, samples);
        for (uint32_t i = 0; i < samples * 2u; i++) {
            stereo[i] = (int16_t)(ripper->pcm[2u * i] | ripper->pcm[2u * i + 1u] << 8);
        }
        Loudness_Add(&ripper->meter, stereo, samples);
        if (!FlacWriter_Add(&ripper->writer, ripper->pcm, samples)) {
            return why_card_failed(ripper);
        }
        end_phase(ripper, count);
        begin_phase(ripper, 1u);
    }
    return RIP_DONE;
}

/* Unreadable means just this song if the reader calls it dead, and otherwise that the
 * drive won't read any. */
static RipResult rip_track(Ripper *ripper, unsigned index) {
    const DockFiles *files = &ripper->host->files;
    const TocTrack *place = &ripper->toc.track[index];
    RippedTrack *track = &ripper->copy.track[index];
    char path[PATH_ROOM];

    ripper->status.track = place->number;
    Name_Copy(ripper->status.title, sizeof(ripper->status.title), ripper->copy.album.track[index].title, NAME_ROOM);

    Reader_Track(&ripper->reader, place->start, place->sectors);
    if (ripper->reader.dead) {
        return RIP_UNREADABLE; /* it has stopped the drive too often */
    }
    if (!hidden_song(ripper, index, path) ||
        !FlacWriter_Open(&ripper->writer, files, path, (uint64_t)place->sectors * SECTOR_SAMPLES, tags_for(ripper, index))) {
        return why_card_failed(ripper);
    }

    AccurateRipSum sum;
    AccurateRip_Start(&sum, place->sectors, edge_track(&ripper->toc, index, false), edge_track(&ripper->toc, index, true));
    Loudness_Start(&ripper->meter, &ripper->heard);
    RipResult result = RIP_DONE;
    for (uint32_t at = 0; at < place->sectors && result == RIP_DONE; at += READER_WINDOW) {
        uint32_t left = place->sectors - at;
        result = copy_window(ripper, place->start + at, left < READER_WINDOW ? left : READER_WINDOW, track, &sum);
    }

    ripper->status.stage = RIP_STAGE_COPYING;
    if (result != RIP_DONE) {
        ripper->writer.failed = true; /* discard buffered data, particularly after losing USB */
    }
    bool saved = FlacWriter_Close(&ripper->writer);
    if (result == RIP_DONE && !ripper->reader.have_audio) {
        ripper->reader.dead = true;
        result = RIP_UNREADABLE;
    }
    if (result == RIP_DONE) {
        track->v1 = sum.v1;
        track->v2 = sum.v2;
        track->peak = ripper->meter.peak;
        track->lufs = Loudness_Of(&ripper->heard);
        for (unsigned bin = 0; bin < LOUDNESS_BINS; bin++) {
            track->blocks += ripper->heard.blocks[bin];
        }
        track->report = ripper->reader.report;
        char gain[10], level[9], name[PATH_ROOM];
        Loudness_Format(track->lufs, track->peak, gain, level);
        Album_FileName(&ripper->copy.album, &ripper->toc, index, name);
        saved = saved && patch_gain(files, path, "TRACK", gain, level) && FlacWriter_AudioSum(files, path, track->sum) == TRACK_MATCH;
        DockFile *file = saved ? add_progress(ripper) : NULL; /* it only counts from here on */
        saved = file && write_track(files, file, place, track, name);
        saved = file && files->close(file) && saved;
        track->done = saved;
        if (saved) {
            Loudness_Merge(&ripper->album_heard, &ripper->heard);
            ripper->status.doubtful += track->report.doubtful;
        } else {
            result = why_card_failed(ripper);
        }
    }
    if (!track->done) {
        files->remove(files->context, path);
        memset(track, 0, sizeof(*track));
    }
    return result;
}

/* Goes on without a song that cannot be read. */
static void leave_out(Ripper *ripper, unsigned index, const uint32_t left[2]) {
    for (unsigned phase = 0; phase < 2u; phase++) {
        uint32_t whole = left[phase] ? ripper->toc.track[index].sectors : 0u;
        uint32_t rest = whole - (left[phase] - ripper->left_in[phase]);
        ripper->left_in[phase] -= rest;
        ripper->work_done += rest;
    }
    ripper->copy.track[index].unread = true;
}

/* --- The whole disc --------------------------------------------------- */

static void find_names(Ripper *ripper) {
    uint32_t size;
    if (NamesDb_Find(&ripper->host->files, &ripper->ids, &ripper->toc, &ripper->album)) {
        /* found */
    } else if ((size = Mmc_ReadCdText(ripper->host->drive, ripper->text, sizeof(ripper->text))) > 0u &&
               Album_FromCdText(&ripper->album, &ripper->toc, ripper->text, size)) {
        /* found on the disc itself */
    } else {
        Album_FromNothing(&ripper->album, &ripper->toc, &ripper->ids);
    }
    Album *album = &ripper->album; /* only what can be read back from a log */
    if (!album->disc || album->disc > album->discs || album->discs > 99u) album->disc = album->discs = 0u;
    if (album->year > 9999u) album->year = 0u;
    Album_Complete(album, &ripper->toc);
}

static void show_album(Ripper *ripper, const Album *album) {
    Name_Copy(ripper->status.album, sizeof(ripper->status.album), album->title, NAME_ROOM);
    Name_Copy(ripper->status.artist, sizeof(ripper->status.artist), album->artist, NAME_ROOM);
}

/* A finished album has nothing to fear from this: only unfinished copies of other discs go, and
 * nothing of those that isn't on a CD. Then loads this disc's own again. */
static RipResult make_room(Ripper *ripper, uint64_t bytes, const char *ours) {
    const DockFiles *files = &ripper->host->files;
    static char name[256];
    for (unsigned index = 0;;) {
        uint64_t available;
        if (!files->free_bytes(files->context, &available)) return RIP_CARD_FAILED;
        if (available >= bytes) break;
        FileStatus status = files->list(files->context, COPY_FOLDER, index, name, sizeof(name));
        if (status != FILE_PRESENT) return status == FILE_MISSING ? RIP_CARD_FULL : RIP_CARD_FAILED;
        if (strncmp(name, ripper->ids.musicbrainz, DISC_ID_LENGTH) != 0 &&
            load_copy(ripper, name) == COPY_THERE && !ripper->copy.ready && throw_away(ripper)) continue;
        index++;
    }
    return !ours[0] || load_copy(ripper, ours) == COPY_THERE ? RIP_DONE : RIP_CARD_FAILED;
}

static RipResult prepare_drive(Ripper *ripper) {
    const RipHost *host = ripper->host;
    if (Mmc_Identify(host->drive, &ripper->identity) == MMC_GONE) {
        return RIP_DRIVE_GONE;
    }
    if (!ripper->settings.offset_known) {
        ripper->settings.offset_known = Offset_Find(&ripper->identity, &ripper->settings.offset);
    }
    ripper->reader.offset = ripper->settings.offset;
    ripper->reader.disc_end = ripper->toc.audio_end;
    ripper->reader.twice = ripper->settings.twice;
    ripper->reader.agree = 3u;
    ripper->reader.attempts = 20u;
    ripper->reader.going_on = going_on;
    ripper->reader.context = ripper;
    ripper->reader.silences = host->silences;
    if (host->silences && strcmp(host->silences->disc, ripper->ids.musicbrainz) != 0) {
        memset(host->silences, 0, sizeof(*host->silences));
        snprintf(host->silences->disc, sizeof(host->silences->disc), "%s", ripper->ids.musicbrainz);
    }
    if (Mmc_LockTray(host->drive, true) == MMC_GONE || Mmc_SetSpeed(host->drive, ripper->settings.speed) == MMC_GONE) {
        return RIP_DRIVE_GONE;
    }
    for (unsigned i = 0; i < ripper->toc.count; i++) { /* the first song may be damaged */
        if (!ripper->toc.track[i].data) {
            Reader_Track(&ripper->reader, ripper->toc.track[i].start, ripper->toc.track[i].sectors);
            if (Reader_Probe(&ripper->reader)) {
                break;
            }
            if (ripper->reader.trouble == MMC_GONE) {
                return RIP_DRIVE_GONE;
            }
        }
    }
    if (!ripper->reader.c2) {
        ripper->reader.twice = ripper->settings.twice = true; /* nothing else would show an error */
    }
    return RIP_DONE;
}

/* True if that differs from what the copy says. */
static bool describe_drive(Ripper *ripper) {
    DiscRecord *copy = &ripper->copy;
    char drive[sizeof(copy->drive)], offset[sizeof(copy->offset)], check[sizeof(copy->check)];
    snprintf(drive, sizeof(drive), "%s %s %s", ripper->identity.vendor, ripper->identity.model, ripper->identity.revision);
    snprintf(offset, sizeof(offset), "%d%s", (int)ripper->reader.offset, ripper->settings.offset_known ? "" : " unknown");
    snprintf(check, sizeof(check), "%s%s", ripper->settings.twice ? "twice" : "once", ripper->reader.c2 ? " c2" : "");
    bool differs = strcmp(drive, copy->drive) != 0 || strcmp(offset, copy->offset) != 0 || strcmp(check, copy->check) != 0;
    strcpy(copy->drive, drive);
    strcpy(copy->offset, offset);
    strcpy(copy->check, check);
    return differs;
}

/* A hidden folder for this copy, with all that is known before the first song. */
static bool begin(Ripper *ripper, bool fresh, bool adding) {
    const DockFiles *files = &ripper->host->files;
    DiscRecord *copy = &ripper->copy;
    char path[PATH_ROOM];
    FileStatus status = FILE_PRESENT;
    for (unsigned number = 1; status == FILE_PRESENT && number <= PLACES_MAX; number++) {
        int n = snprintf(ripper->place, sizeof(ripper->place), COPY_FOLDER "/%s", ripper->ids.musicbrainz);
        if (number > 1u) snprintf(ripper->place + n, sizeof(ripper->place) - (size_t)n, "-%u", number);
        status = files->look(files->context, ripper->place);
    }
    if (status != FILE_MISSING) return false;
    memset(copy, 0, sizeof(*copy));
    strcpy(copy->id, ripper->ids.musicbrainz);
    copy->toc = ripper->toc;
    copy->album = ripper->album;
    copy->fresh = fresh;
    copy->adding = adding;
    if (adding) strcpy(copy->folder, ripper->log.folder);
    (void)describe_drive(ripper);

    if (!in_place(ripper, PROGRESS, path) || !Files_MakeWayFor(files, path)) return false;
    DockFile *file = files->open(files->context, path, true);
    if (!file) return false;
    bool ok = write_head(files, file, "nuno-copy", copy);
    for (unsigned i = 0; i < copy->toc.count && ok; i++) {
        ok = copy->toc.track[i].data || write_names(files, file, copy, i, false);
    }
    ok = ok && (!fresh || put_line(files, file, "fresh")) && (!adding || put_line(files, file, "adding %s", copy->folder)) &&
         put_line(files, file, "begin");
    ok = files->close(file) && ok;
    ripper->noted = fresh && ok;
    return ok && in_place(ripper, HIDDEN_ALBUM, path) && files->make_folder(files->context, path);
}

/* Only the songs that count stay in the hidden album. The others may be half-written. */
static bool tidy_up(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    const DiscRecord *copy = &ripper->copy;
    static char name[256];
    char album[PATH_ROOM], path[PATH_ROOM], song[PATH_ROOM];
    if (!in_place(ripper, HIDDEN_ALBUM, album) || !files->make_folder(files->context, album)) return false;
    for (unsigned index = 0;;) {
        FileStatus status = files->list(files->context, album, index, name, sizeof(name));
        if (status != FILE_PRESENT) return status == FILE_MISSING;
        int n = snprintf(path, sizeof(path), "%s/%s", album, name);
        if (n < 0 || n >= (int)sizeof(path)) return false;
        bool counts = false;
        for (unsigned i = 0; i < copy->toc.count && !counts; i++) {
            counts = copy->track[i].done && !copy->track[i].kept && hidden_song(ripper, i, song) && strcmp(song, path) == 0;
        }
        if (counts) {
            index++;
            continue;
        }
        files->remove(files->context, path);
        if (files->look(files->context, path) != FILE_MISSING) return false;
    }
}

/* Goes on with a copy that was cut short, perhaps with another drive. */
static bool go_on(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    const DiscRecord *copy = &ripper->copy;
    if (describe_drive(ripper)) {
        DockFile *file = add_progress(ripper);
        bool ok = file && put_line(files, file, "drive %s", copy->drive) && put_line(files, file, "offset %s", copy->offset) &&
                  put_line(files, file, "check %s", copy->check);
        if (!file || !files->close(file) || !ok) return false;
    }
    return true;
}

/* The new album gets the picture that the old one has. One that can't be read stays where it is. */
static bool copy_cover(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    char from[PATH_ROOM], album[PATH_ROOM], to[PATH_ROOM];
    if (!in_place(ripper, HIDDEN_ALBUM, album)) return false;
    for (unsigned i = 0; i < sizeof(COVERS) / sizeof(COVERS[0]); i++) {
        if (snprintf(from, sizeof(from), "%s/%s", ripper->log.folder, COVERS[i]) >= (int)sizeof(from) ||
            snprintf(to, sizeof(to), "%s/%s", album, COVERS[i]) >= (int)sizeof(to)) return true;
        FileStatus status = files->look(files->context, from);
        if (status == FILE_UNKNOWN) return false;
        if (status == FILE_MISSING) continue;
        DockFile *in = files->open(files->context, from, false);
        if (!in) return true;
        DockFile *out = files->open(files->context, to, true);
        bool read = true, written = out != NULL;
        for (size_t got = 1u; read && written && got > 0u;) {
            read = files->read(in, ripper->writer.buffer, sizeof(ripper->writer.buffer), &got);
            written = !read || got == 0u || files->write(out, ripper->writer.buffer, got);
        }
        read = files->close(in) && read;
        written = out && files->close(out) && written;
        if (!read || !written) files->remove(files->context, to);
        return written;
    }
    return true;
}

/* The last things that change in the hidden album. After the "ready" line it only goes forwards. */
static bool make_ready(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    DiscRecord *copy = &ripper->copy;
    char path[PATH_ROOM];
    if (copy->adding && ripper->log.gain[0]) { /* like the rest of the album */
        strcpy(copy->gain, ripper->log.gain);
        strcpy(copy->peak, ripper->log.peak);
    } else {
        uint16_t peak = 0;
        for (unsigned i = 0; i < copy->toc.count; i++) {
            if (copy->track[i].peak > peak) peak = copy->track[i].peak;
        }
        Loudness_Format(Loudness_Of(&ripper->album_heard), peak, copy->gain, copy->peak);
    }
    for (unsigned i = 0; i < copy->toc.count; i++) {
        if (copy->track[i].done && !copy->track[i].kept &&
            (!hidden_song(ripper, i, path) || !patch_gain(files, path, "ALBUM", copy->gain, copy->peak))) return false;
    }
    if (!tidy_up(ripper) || (!copy->adding && ripper->log.complete && !copy_cover(ripper))) return false;
    copy->replaces = ripper->log.complete ? ripper->log.crc : 0u;
    forget_destination(copy);
    DockFile *file = add_progress(ripper);
    bool ok = file != NULL;
    for (unsigned i = 0; i < copy->toc.count && ok; i++) { /* the log is about to be written anew */
        const RippedTrack *track = &copy->track[i];
        if (track->kept) {
            ok = write_track(files, file, &copy->toc.track[i], track, track->path);
        } else if (!track->done && !copy->toc.track[i].data) {
            /* A supplied song may have displaced one that progress still says is in the hidden album. */
            ok = put_line(files, file, "missing %u title %s", copy->toc.track[i].number, copy->album.track[i].title);
        }
    }
    ok = ok && put_line(files, file, "ready %s %s %08x", copy->gain, copy->peak, (unsigned)copy->replaces);
    copy->ready = file && files->close(file) && ok;
    return copy->ready && check_songs(ripper) && copy->ready;
}

static RipResult run(Ripper *ripper, bool again) {
    const RipHost *host = ripper->host;
    const Toc *toc = &ripper->toc;
    DiscRecord *copy = &ripper->copy, *log = &ripper->log;
    MmcResult contents = MMC_REFUSED;
    for (unsigned i = 0; i < 3u && contents == MMC_REFUSED; i++) {
        contents = Mmc_ReadToc(host->drive, &ripper->toc);
    }
    if (contents != MMC_OK) {
        return contents == MMC_GONE ? RIP_DRIVE_GONE : RIP_UNREADABLE;
    }
    if (toc->audio_tracks == 0u) {
        return RIP_NO_AUDIO;
    }
    Toc_Identify(toc, &ripper->ids);
    find_names(ripper);
    show_album(ripper, &ripper->album);
    for (unsigned i = 0; i < toc->count; i++) {
        if (!toc->track[i].data) {
            ripper->status.tracks = toc->track[i].number; /* the last one with music */
        }
    }

    /* First what is on the card. */
    char ours[PATH_ROOM];
    bool finished = false;
    if (!put_in_order(ripper, again, ours, &finished) || read_log(ripper, ripper->ids.musicbrainz) == READ_FAILED ||
        (log->complete && !look_at_album(ripper))) return RIP_CARD_FAILED;
    bool some = false, all = log->complete;
    for (unsigned i = 0; i < toc->count && log->complete; i++) {
        bool there = log->track[i].here || log->track[i].theirs;
        some = some || there;
        all = all && (there || toc->track[i].data);
    }
    if (ours[0] && load_copy(ripper, ours) != COPY_THERE) return RIP_CARD_FAILED;
    if (ours[0] && again) {
        (void)throw_away(ripper); /* if it won't go, the new one gets another folder */
        ours[0] = '\0';
    }
    const bool fresh = again || (ours[0] && copy->fresh), adding = some && !fresh;
    /* The songs that an album lacks get its names. And for a disc that nobody knows, somebody may
     * have thought of some. */
    if (adding || (log->complete && ripper->album.source == NAMES_NONE && log->album.source != NAMES_NONE)) {
        ripper->album = log->album;
    }
    if (!fresh) {
        TrackMatch there = all ? TRACK_MATCH : look_for_album(ripper, &ripper->album);
        if (there == TRACK_OTHER && ours[0]) there = look_for_album(ripper, &copy->album);
        if (there == TRACK_ERROR) return RIP_CARD_FAILED;
        if (there == TRACK_MATCH) {
            if (ours[0]) (void)throw_away(ripper);
            show_album(ripper, all ? &log->album : &ripper->album);
            for (unsigned i = 0; i < toc->count && all; i++) ripper->status.doubtful += log->track[i].report.doubtful;
            return finished ? RIP_DONE : RIP_ALREADY_THERE;
        }
    }
    if (ours[0]) { /* go on with that one, unless there is nothing in it or the album has other names by now */
        bool saved = false, renamed = (adding || ripper->album.source == NAMES_USER) && !same_names(&copy->album, &ripper->album, toc->count);
        for (unsigned i = 0; i < toc->count; i++) saved = saved || (copy->track[i].done && !copy->track[i].kept);
        if (!saved || renamed || copy->adding != adding || (adding && strcmp(copy->folder, log->folder) != 0)) {
            (void)throw_away(ripper);
            ours[0] = '\0';
        } else {
            ripper->album = copy->album;
        }
    }
    show_album(ripper, &ripper->album);

    uint32_t sectors = 0;
    for (unsigned i = 0; i < toc->count; i++) {
        bool there = (adding && (log->track[i].here || log->track[i].theirs)) || (ours[0] && copy->track[i].done && !copy->track[i].kept);
        sectors += there ? 0u : toc->track[i].sectors;
    }
    /* Free a half-written song before counting the room needed to start it again. */
    if (ours[0] && !tidy_up(ripper)) return why_card_failed(ripper);
    RipResult result = make_room(ripper, (uint64_t)sectors * SECTOR_BYTES + SPARE_BYTES, ours);
    if (result != RIP_DONE || (result = prepare_drive(ripper)) != RIP_DONE) {
        return result;
    }
    if (!ours[0] && !begin(ripper, fresh, adding)) {
        return why_card_failed(ripper);
    }
    for (unsigned i = 0; i < toc->count; i++) {
        RippedTrack *track = &copy->track[i];
        if (adding && (log->track[i].here || log->track[i].theirs)) {
            *track = log->track[i];
            track->done = track->kept = track->here;
            track->unread = false;
        } else if (track->kept || track->unread) {
            memset(track, 0, sizeof(*track)); /* an earlier attempt got as far as updating progress */
        }
        if (track->done) {
            Loudness_MergeFlat(&ripper->album_heard, track->lufs, track->blocks);
            ripper->status.doubtful += track->report.doubtful;
        }
    }
    if (ours[0] && !go_on(ripper)) {
        return why_card_failed(ripper);
    }

    ripper->left_in[0] = ripper->settings.twice ? sectors : 0u;
    ripper->left_in[1] = sectors;
    ripper->work_total = (uint64_t)ripper->left_in[0] + sectors;
    for (unsigned i = 0; i < toc->count; i++) {
        if (toc->track[i].data || copy->track[i].done || copy->track[i].theirs) {
            continue;
        }
        const uint32_t left[2] = { ripper->left_in[0], ripper->left_in[1] };
        result = rip_track(ripper, i);
        if (result == RIP_UNREADABLE && ripper->reader.dead) {
            leave_out(ripper, i, left);
        } else if (result != RIP_DONE) {
            return result;
        }
    }

    bool got_some = false, had_it = false;
    for (unsigned i = 0; i < toc->count; i++) {
        const RippedTrack *track = &copy->track[i];
        ripper->status.unread += track->unread;
        got_some = got_some || (track->done && !track->kept);
        had_it = had_it || (track->unread && fresh && (log->track[i].here || log->track[i].theirs));
    }
    if (!got_some) { /* so all is as it was */
        (void)throw_away(ripper);
        return adding ? RIP_PARTLY : RIP_UNREADABLE;
    }
    if (had_it) { /* don't swap an album for one that lacks a song */
        return RIP_OLD_KEPT;
    }
    ripper->status.stage = RIP_STAGE_FINISHING;
    (void)tell(ripper);
    if (!make_ready(ripper) || finish(ripper) != FINISH_DONE) {
        return why_card_failed(ripper);
    }
    return ripper->status.unread ? RIP_PARTLY : RIP_DONE;
}

/* "Songs 3, 5 and 7 can't be read." It has to fit two lines of the player's screen. */
static void say_unread(Ripper *ripper, bool old_kept) {
    char *message = ripper->status.message;
    const size_t room = sizeof(ripper->status.message);
    unsigned unread = ripper->status.unread, said = 0u;
    size_t n = 0u;
    if (unread > (old_kept ? 1u : 5u)) {
        n = (size_t)snprintf(message, room, "%u songs", unread);
    } else {
        for (unsigned i = 0; i < ripper->toc.count; i++) {
            if (ripper->copy.track[i].unread) {
                const char *before = said > 0u ? (said + 1u == unread ? " and " : ", ") : unread == 1u ? "Song " : "Songs ";
                n += (size_t)snprintf(message + n, room - n, "%s%u", before, ripper->toc.track[i].number);
                said++;
            }
        }
    }
    snprintf(message + n, room - n, " can't be read.%s", old_kept ? " Old copy kept." : "");
}

RipResult Ripper_Run(Ripper *ripper, const RipHost *host, const RipSettings *settings, uint32_t *seen, bool again) {
    memset(ripper, 0, sizeof(*ripper));
    ripper->host = host;
    ripper->settings = *settings;
    ripper->reader.drive = host->drive;
    ripper->reader.seen = seen;
    ripper->status = (RipStatus){ .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_IDENTIFYING };
    RipResult result = tell(ripper) ? run(ripper, again) : RIP_STOPPED;
    Mmc_LockTray(host->drive, false);
    bool done = result == RIP_DONE || result == RIP_PARTLY;
    ripper->status.stage = done ? RIP_STAGE_DONE : result == RIP_ALREADY_THERE ? RIP_STAGE_ALREADY : RIP_STAGE_FAILED;
    ripper->status.permille = done ? 1000u : ripper->status.permille;
    ripper->status.seconds_left = 0u;
    snprintf(ripper->status.message, sizeof(ripper->status.message), "%s", RipResult_Text(result));
    if (result == RIP_PARTLY || result == RIP_OLD_KEPT) {
        say_unread(ripper, result == RIP_OLD_KEPT);
    }
    (void)host->report(host->context, &ripper->status);
    return result;
}

const char *RipResult_Text(RipResult result) {
    switch (result) {
        case RIP_DONE:          return "Done";
        case RIP_PARTLY:
        case RIP_OLD_KEPT:      return "Some songs can't be read";
        case RIP_ALREADY_THERE: return "Already on this nuno";
        case RIP_NO_AUDIO:      return "Not a music CD";
        case RIP_UNREADABLE:    return "Can't read this disc";
        case RIP_CARD_FULL:     return "The card is full";
        case RIP_CARD_FAILED:   return "Can't write to the card";
        case RIP_DRIVE_GONE:    return "The CD drive stopped";
        case RIP_STOPPED:       return "Put the disc back to finish";
    }
    return "";
}
