#include "ripper.h"

#include "names_db.h"
#include "offsets.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define SPARE_BYTES   (4u * 1024u * 1024u)
#define SAME_NAME_MAX 20u
#define PART_FILE     LOG_FOLDER "/copying.tmp"
#define NEW_LOG       LOG_FOLDER "/new.tmp"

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

/* --- Log: the record of a disc, and where to carry on ------------------ */

/* Each start is a space, up to ten decimal digits and an optional data flag.
 * Leave room for "toc", the lead-out, newline and terminator when reading. */
#define TOC_STARTS_ROOM (TOC_MAX_TRACKS * 12u + 1u)
#define LOG_LINE_ROOM (TOC_STARTS_ROOM + 3u + 11u + 1u)
_Static_assert(LOG_LINE_ROOM >= PATH_ROOM + 160u, "Log reader must also fit a track line");

static void log_path(const Ripper *ripper, char out[PATH_ROOM]) {
    snprintf(out, PATH_ROOM, LOG_FOLDER "/%s.txt", ripper->ids.musicbrainz);
}

static bool put_line(const DockFiles *files, DockFile *file, const char *format, ...) __attribute__((format(printf, 3, 4)));
static bool put_line(const DockFiles *files, DockFile *file, const char *format, ...) {
    char line[PATH_ROOM + 160u];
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

static bool track_path(const Ripper *ripper, unsigned index, char path[PATH_ROOM]) {
    return path_in(ripper->folder, &ripper->album, &ripper->toc, index, path);
}

static bool in_folder(const char *path, const char *folder) {
    const char *slash = strrchr(path, '/');
    return slash && (size_t)(slash - path) == strlen(folder) && strncmp(path, folder, strlen(folder)) == 0;
}

/* Only one install can precede its log entry. We copy the readable songs
 * in order, then move any retained songs that belong in the new folder. */
static unsigned next_install(const Ripper *ripper) {
    unsigned kept = ripper->toc.count;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        if (ripper->toc.track[i].data) continue;
        if (!track->done && !track->unread) return i;
        if (track->done && track->unread && kept == ripper->toc.count && !in_folder(track->path, ripper->folder)) {
            kept = i;
        }
    }
    return kept;
}

static bool write_names(const DockFiles *files, DockFile *file, const Album *album, const char *prefix) {
    return put_line(files, file, "%snames %s", prefix, SOURCES[album->source]) &&
           put_line(files, file, "%sartist %s", prefix, album->artist) &&
           put_line(files, file, "%salbum %s", prefix, album->title) &&
           (!album->year || put_line(files, file, "%syear %u", prefix, album->year)) &&
           (!album->genre[0] || put_line(files, file, "%sgenre %s", prefix, album->genre)) &&
           (!album->disc || put_line(files, file, "%sdiscnumber %u %u", prefix, album->disc, album->discs));
}

static bool write_track(const DockFiles *files, DockFile *file, const char *kind, const TocTrack *place,
                        const RippedTrack *track) {
    if (!put_line(files, file, "%s %u sectors %u crc %08x ar1 %08x ar2 %08x peak %u loud %d blocks %u reread %u doubtful %u lost %u file %s",
                  kind, place->number, (unsigned)place->sectors, (unsigned)track->crc, (unsigned)track->v1, (unsigned)track->v2,
                  track->peak, (int)lroundf(track->lufs * 100.0f), (unsigned)track->blocks, (unsigned)track->report.reread,
                  (unsigned)track->report.doubtful, (unsigned)track->report.lost, track->path)) return false;
    /* Older readers must not attribute the new measurements to the original. */
    const char *spot = strcmp(kind, "ready") == 0 ? "ready spot" :
                       strcmp(kind, "original") == 0 ? "original spot" : "spot";
    for (unsigned s = 0; s < track->report.spots && s < READER_SPOTS; s++) {
        if (!put_line(files, file, "%s %u %u %u", spot, place->number, (unsigned)track->report.spot[s].first,
                      (unsigned)track->report.spot[s].count)) return false;
    }
    return true;
}

/* The song counts as ours the way it is now. A strange one can't be told from a changed one
 * later, so then its file ID has to do. False if the card could not be read. */
static bool take_metadata(const DockFiles *files, const char *path, RippedTrack *track, uint64_t id) {
    MetadataResult result = FlacWriter_MetadataCrc(files, path, &track->metadata_crc);
    if (result == METADATA_FAILED) return false;
    track->has_metadata_crc = result == METADATA_KNOWN;
    if (!track->has_metadata_crc && !id && files->identify(files->context, path, &id) != FILE_PRESENT) return false;
    track->file_id = track->has_metadata_crc ? 0 : id;
    return track->has_metadata_crc || track->file_id;
}

static bool write_install(const DockFiles *files, DockFile *file, const TocTrack *place,
                          const RippedTrack *track, uint64_t id) {
    const FlacMetadataCrc *crc = &track->metadata_crc;
    unsigned high = (unsigned)(id >> 32), low = (unsigned)id;
    return write_track(files, file, "ready", place, track) &&
           (track->has_metadata_crc ? put_line(files, file, "install %08x %08x metadata %08x %08x %08x", high, low,
                                               (unsigned)crc->fixed, (unsigned)crc->gain, (unsigned)crc->peak)
                                    : put_line(files, file, "install %08x %08x", high, low));
}

/* The next regular log update replaces what is added this way. */
static DockFile *add_to_log(const DockFiles *files, const char *path) {
    DockFile *file = files->edit(files->context, path);
    uint64_t end = file ? files->size(file) : 0u;
    if (file && (!end || !files->seek(file, end))) {
        files->close(file);
        file = NULL;
    }
    return file;
}

/* Record the temporary file's identity and metadata before the rename. */
static bool prepare_install(Ripper *ripper, unsigned index) {
    const DockFiles *files = &ripper->host->files;
    uint64_t id;
    RippedTrack *track = &ripper->track[index];
    if (files->identify(files->context, PART_FILE, &id) != FILE_PRESENT || !id || !take_metadata(files, PART_FILE, track, id)) {
        return false;
    }
    char path[PATH_ROOM];
    log_path(ripper, path);
    DockFile *file = add_to_log(files, path);
    if (!file) return false;
    bool ok = write_install(files, file, &ripper->toc.track[index], track, id);
    return files->close(file) && ok;
}

/* After a restart the log can reconstruct only an approximation of album
 * loudness. Keep the exact tag values once we have everything to finish. */
static void album_gain(Ripper *ripper) {
    if (ripper->album_gain[0]) return;
    uint16_t peak = 0;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->track[i].peak > peak) peak = ripper->track[i].peak;
    }
    Loudness_Format(Loudness_Of(&ripper->album_heard), peak, ripper->album_gain, ripper->album_peak);
}

/* Each song has one of three lines. "track": it is there. "previous": the same for an
 * earlier copy's file, which stays until there is a new one. "missing": it isn't there,
 * and in a complete log that means it could not be read. */
static bool write_log(Ripper *ripper, bool complete, const RippedTrack *rollback) {
    const DockFiles *files = &ripper->host->files;
    const Toc *toc = &ripper->toc;
    /* Even the first new.tmp can survive a disconnect. Never start one
     * with an ambiguous pending record after a failed card lookup. */
    unsigned next = complete ? toc->count : next_install(ripper);
    char pending[PATH_ROOM];
    FileStatus status = FILE_MISSING;
    uint64_t id = 0;
    if (next < toc->count) {
        if (!track_path(ripper, next, pending)) return false;
        status = files->identify(files->context, pending, rollback ? &id : NULL);
        if (status == FILE_UNKNOWN) return false;
    }
    if (rollback && (!id || strcmp(pending, rollback->path) != 0)) return false;

    char path[PATH_ROOM];
    log_path(ripper, path);
    DockFile *file = Files_MakeWayFor(files, path) ? files->open(files->context, NEW_LOG, true) : NULL;
    if (!file) {
        return false;
    }

    bool ok = put_line(files, file, "nuno-rip 1") &&
              put_line(files, file, "disc %s", ripper->ids.musicbrainz) &&
              put_line(files, file, "freedb %08x", (unsigned)ripper->ids.freedb) &&
              put_line(files, file, "accuraterip %03u-%08x-%08x-%08x", toc->audio_tracks, (unsigned)ripper->ids.accuraterip[0],
                       (unsigned)ripper->ids.accuraterip[1], (unsigned)ripper->ids.freedb);
    char starts[TOC_STARTS_ROOM];
    size_t n = 0;
    for (unsigned i = 0; i < toc->count; i++) {
        n += (size_t)snprintf(starts + n, sizeof(starts) - n, " %u%s", (unsigned)toc->track[i].start, toc->track[i].data ? "d" : "");
    }
    ok = ok && files->write(file, "toc", 3u) && files->write(file, starts, n) && put_line(files, file, " %u", (unsigned)toc->leadout);
    /* Keep the original names until one replacement succeeds. If every song
     * fails, even across a restart, the original album is still intact. */
    bool replacing = !complete && ripper->replacing;
    const Album *album = replacing ? &ripper->before.album : &ripper->album;
    bool twice = replacing ? ripper->before.twice : ripper->settings.twice;
    bool c2 = replacing ? ripper->before.c2 : ripper->reader.c2;
    ok = ok && put_line(files, file, "first %u", toc->first) &&
         put_line(files, file, "drive %s %s %s", ripper->identity.vendor, ripper->identity.model, ripper->identity.revision) &&
         put_line(files, file, "offset %d%s", (int)ripper->reader.offset, ripper->settings.offset_known ? "" : " unknown") &&
         put_line(files, file, "check %s%s", twice ? "twice" : "once", c2 ? " c2" : "") &&
         write_names(files, file, album, "") &&
         put_line(files, file, "folder %s", replacing ? ripper->before.folder : ripper->folder);
    if (ok && !complete && ripper->forced) ok = put_line(files, file, "forced");
    if (ok && ripper->leaving.original.path[0]) {
        unsigned number = ripper->leaving.number;
        const RippedTrack *original = &ripper->leaving.original;
        ok = put_line(files, file, "moved %u file %s", number, original->path) &&
             write_track(files, file, "original", &toc->track[number - toc->first], original);
    }
    if (ok && replacing) {
        ok = put_line(files, file, "replacing") && put_line(files, file, "into %s", ripper->folder) &&
             write_names(files, file, &ripper->album, "target ");
    }
    if (ok && next < toc->count) {
        ok = put_line(files, file, "pending %u file %s", toc->track[next].number, pending);
        if (ok && status == FILE_MISSING) ok = put_line(files, file, "install none");
        /* If removing the destination fails, recover only that particular install. */
        if (ok && rollback) ok = write_install(files, file, &toc->track[next], rollback, id);
    } else if (ok && !complete && !replacing) {
        album_gain(ripper);
        ok = put_line(files, file, "finishing %s %s", ripper->album_gain, ripper->album_peak);
    }
    for (unsigned i = 0; i < toc->count && ok; i++) {
        const RippedTrack *track = &ripper->track[i];
        if (toc->track[i].data) {
            continue;
        }
        /* Previous files have the old titles. Preserve the lookup that
         * supplied the destinations, even if the database changes later. */
        if (replacing) {
            const Album *target = &ripper->album;
            if (!put_line(files, file, "target title %u %s", toc->track[i].number, target->track[i].title) ||
                (target->track[i].artist[0] && !put_line(files, file, "target performer %u %s", toc->track[i].number, target->track[i].artist))) {
                ok = false;
                break;
            }
        } else if (!complete && track->earlier && (!track->done || track->unread) &&
                   !put_line(files, file, "title %u %s", toc->track[i].number, album->track[i].title)) {
            ok = false;
            break;
        }
        if (album->track[i].artist[0] && !put_line(files, file, "performer %u %s", toc->track[i].number, album->track[i].artist)) {
            ok = false;
            break;
        }
        if (!track->done && !track->earlier) {
            ok = put_line(files, file, "missing %u title %s", toc->track[i].number, album->track[i].title);
            continue;
        }
        ok = write_track(files, file, track->done ? "track" : "previous", &toc->track[i], track);
        if (ok && !complete && track->done && track->has_metadata_crc) {
            const FlacMetadataCrc *crc = &track->metadata_crc;
            ok = put_line(files, file, "metadata %u %08x %08x %08x", toc->track[i].number,
                          (unsigned)crc->fixed, (unsigned)crc->gain, (unsigned)crc->peak);
            if (ok && ripper->album_gain[0] && (crc->gain_split.first || crc->peak_split.first)) {
                ok = put_line(files, file, "split %u %u %08x %u %08x", toc->track[i].number,
                              crc->gain_split.first, (unsigned)crc->gain_split.tail,
                              crc->peak_split.first, (unsigned)crc->peak_split.tail);
            }
        } else if (ok && !complete && track->done && track->file_id) {
            ok = put_line(files, file, "identity %u %08x %08x", toc->track[i].number,
                          (unsigned)(track->file_id >> 32), (unsigned)track->file_id);
        }
        /* Keep this warning through a restart, but not on the next insertion. */
        if (ok && !complete && track->unread) {
            ok = put_line(files, file, "kept %u", toc->track[i].number);
        }
    }
    ok = ok && (!complete || put_line(files, file, "complete"));
    ok = files->close(file) && ok;
    return ok && files->rename(files->context, NEW_LOG, path, true);
}

/* "/Music/A/B/2-03 Title.flac" -> "Title" */
static void title_from_path(char out[NAME_ROOM], const char *path) {
    const char *name = strrchr(path, '/');
    name = name ? name + 1 : path;
    const char *title = strchr(name, ' ');
    const char *end = strrchr(name, '.');
    if (title && end && end > title + 1) {
        Name_Copy(out, NAME_ROOM, title + 1, (size_t)(end - title - 1));
    }
}

/* The rest of an album gets the names that the songs before it have, even if the disc or
 * the list of names has better ones by now. Otherwise the player would show two albums. */
static void keep_names(Ripper *ripper) {
    Album *album = &ripper->album;
    const Album *saved = &ripper->before.album;
    bool same = album->source == saved->source && !ripper->before.pending;
    /* Old logs have only the album and artist. The same lookup can still
     * supply the other fields where the log has none. */
    if (!same || saved->year) album->year = saved->year;
    if (!same || saved->genre[0]) strcpy(album->genre, saved->genre);
    if (!same || saved->disc) {
        album->disc = saved->disc;
        album->discs = saved->discs;
    }
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (!same || saved->track[i].artist[0]) {
            strcpy(album->track[i].artist, saved->track[i].artist);
        }
        if (saved->track[i].title[0]) {
            strcpy(album->track[i].title, saved->track[i].title);
        } else if (!same && ripper->track[i].earlier) {
            title_from_path(album->track[i].title, ripper->track[i].path);
        }
    }
    album->source = saved->source;
    strcpy(album->artist, saved->artist);
    strcpy(album->title, saved->title);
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
    } else if (sscanf(line, "performer %u %n", &number, &name) == 1 && name > 0) {
        unsigned i = number - toc->first;
        if (i < toc->count) {
            Name_Copy(album->track[i].artist, NAME_ROOM, line + name, NAME_ROOM);
        }
    } else if (sscanf(line, "title %u %n", &number, &name) == 1 && name > 0) {
        unsigned i = number - toc->first;
        if (i < toc->count) {
            Name_Copy(album->track[i].title, NAME_ROOM, line + name, NAME_ROOM);
        }
    }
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

/* Replacing a file takes FAT three steps: the old one goes, the new one gets its second name, and
 * then loses its first. If the card is unplugged in between, a song or a log has only its temporary
 * name, or two names for the same data, and removing either would free what the other needs.
 * Finishes the job. False if the card failed, and then both files must stay as they are. */
static bool settle_rename(const DockFiles *files, const char *from, const char *to, bool only_one) {
    uint64_t here, there;
    if (files->identify(files->context, from, &here) != FILE_PRESENT) return false;
    FileStatus status = files->identify(files->context, to, &there);
    if (status == FILE_UNKNOWN) return false;
    bool half_done = status == FILE_MISSING ? only_one : here && here == there;
    return !half_done || (Files_MakeWayFor(files, to) && files->rename(files->context, from, to, true));
}

/* For a file that might share its data with another. Better to lose some space than a song. */
static bool drop(const DockFiles *files, const char *path) {
    if (!files->detach(files->context, path)) return false;
    files->remove(files->context, path);
    return true;
}

/* A log that only has its temporary name is whole, because the old one stays until it is.
 * A failed read stops the copy, as the next try may do better. Insisting gets past it. */
static bool settle_log(const DockFiles *files, bool insist) {
    if (files->identify(files->context, NEW_LOG, NULL) == FILE_MISSING) return true;
    char head[64], disc[DISC_ID_LENGTH + 1u], path[PATH_ROOM];
    size_t got = 0;
    DockFile *file = files->open(files->context, NEW_LOG, false);
    if (!file) return false;
    bool ok = files->read(file, head, sizeof(head) - 1u, &got);
    if (!files->close(file) || !ok) return insist && drop(files, NEW_LOG);
    head[got] = '\0';
    if (sscanf(head, "nuno-rip 1 disc %28[A-Za-z0-9._-]", disc) == 1 && strlen(disc) == DISC_ID_LENGTH) {
        snprintf(path, sizeof(path), LOG_FOLDER "/%s.txt", disc);
        if (!settle_rename(files, NEW_LOG, path, true)) return false;
    }
    files->remove(files->context, NEW_LOG);
    return true;
}

/* The song may belong to a disc that is no longer in the drive, so its log is the one to ask. */
static bool settle_song(const DockFiles *files, bool insist) {
    uint64_t part, install = 0;
    FileStatus status = files->identify(files->context, PART_FILE, &part);
    if (status != FILE_PRESENT || !part) return status != FILE_UNKNOWN;
    char disc[DISC_ID_LENGTH + 1u], path[PATH_ROOM], destination[PATH_ROOM] = "", original[PATH_ROOM] = "";
    if (!FlacWriter_DiscOf(files, PART_FILE, disc, sizeof(disc))) return insist && drop(files, PART_FILE);
    if (strlen(disc) != DISC_ID_LENGTH) return true;
    snprintf(path, sizeof(path), LOG_FOLDER "/%s.txt", disc);
    if (!open_log(files, path)) {
        return files->identify(files->context, path, NULL) == FILE_MISSING || (insist && drop(files, PART_FILE));
    }
    unsigned number, pending = 0, high, low;
    for (char *line; (line = next_line(files)) != NULL;) {
        const char *name = strstr(line, " file ");
        if (name && strlen(name + 6) >= PATH_ROOM) continue;
        if (name && sscanf(line, "pending %u", &number) == 1) {
            pending = number;
            strcpy(destination, name + 6);
        } else if (name && sscanf(line, "previous %u", &number) == 1 && number == pending) {
            strcpy(original, name + 6);
        } else if (sscanf(line, "install %x %x", &high, &low) == 2) {
            install = (uint64_t)high << 32 | low;
        } else if (strcmp(line, "install none") == 0) {
            install = 0;
        }
    }
    if (!files->close(s_log.file) || !s_log.ok) return insist && drop(files, PART_FILE);
    if (strncmp(destination, "/Music/", 7u) != 0) return !s_log.damaged || drop(files, PART_FILE);
    /* If the original has gone already, the new song is the only one there is. */
    FileStatus old = original[0] ? files->identify(files->context, original, NULL) : FILE_PRESENT;
    if (old == FILE_UNKNOWN || !settle_rename(files, PART_FILE, destination, old == FILE_MISSING && install == part)) return false;
    if (install != part || (status = files->identify(files->context, PART_FILE, NULL)) != FILE_PRESENT) return status != FILE_UNKNOWN;
    /* It never got its name, so whatever has that name now, or gets it later, isn't ours. Only the
     * temporary file shows that, and the disc in the drive is about to take it away. Start a fresh
     * line in case the card filled up partway through an earlier attempt. */
    DockFile *file = add_to_log(files, path);
    /* If the old log stays read-only, holding the button
     * lets another disc proceed without freeing the clusters named in that log. */
    if (!file) return insist && drop(files, PART_FILE);
    /* Keep the evidence on a short write, even when the button was held. */
    bool ok = put_line(files, file, "\ninstall none");
    return files->close(file) && ok;
}

/* A failed check must leave the log and the album alone until the card
 * answers again. Only a missing file or a different song frees its place. */
static bool logged_track(const Ripper *ripper, const char *path, unsigned number, bool *ok) {
    TrackMatch match = FlacWriter_CheckTrack(&ripper->host->files, path, ripper->ids.musicbrainz, number);
    if (match == TRACK_ERROR) *ok = false;
    return match == TRACK_MATCH;
}

/* A cut between sectors leaves the new beginning and the old end. Only
 * accept that combination at the boundary recorded before patching. */
static bool interrupted_tag(const FlacTagSplit *before, const FlacTagSplit *now, const char *target) {
    return now->first && now->first == before->first && now->tail == before->tail &&
           now->head == Crc32(0, target, now->first);
}

/* FAT can give a replacement the same first cluster. Check the metadata
 * recorded before the rename as well, when the log has it. */
static bool same_metadata(const Ripper *ripper, const RippedTrack *track, bool *ok) {
    if (!track->has_metadata_crc) {
        if (!track->file_id) return true; /* older logs and pending installs checked by the caller */
        const DockFiles *files = &ripper->host->files;
        uint64_t id;
        *ok = files->identify(files->context, track->path, &id) == FILE_PRESENT && id;
        return *ok && id == track->file_id;
    }
    FlacMetadataCrc now, before = track->metadata_crc;
    MetadataResult result = FlacWriter_MetadataCrc(&ripper->host->files, track->path, &now);
    *ok = result != METADATA_FAILED;
    if (result != METADATA_KNOWN || now.fixed != before.fixed) return false;
    if (!ripper->album_gain[0]) return now.gain == before.gain && now.peak == before.peak;
    return (now.gain == before.gain || now.gain == Crc32(0, ripper->album_gain, 9) ||
            interrupted_tag(&before.gain_split, &now.gain_split, ripper->album_gain)) &&
           (now.peak == before.peak || now.peak == Crc32(0, ripper->album_peak, 8) ||
            interrupted_tag(&before.peak_split, &now.peak_split, ripper->album_peak));
}

static bool recover_install(Ripper *ripper, const RippedTrack *ready, bool installed) {
    const DockFiles *files = &ripper->host->files;
    unsigned number = ripper->before.pending;
    const char *path = ripper->before.destination;
    RippedTrack *old = &ripper->track[number - ripper->toc.first];
    TrackMatch match = FlacWriter_CheckTrack(files, path, ripper->ids.musicbrainz, number);
    if (match != TRACK_MATCH) return match == TRACK_OTHER;

    FileRelation relation = FILES_DISTINCT;
    if (old->earlier) {
        relation = strcmp(old->path, path) == 0 ? FILES_SAME : files->compare(files->context, old->path, path);
        if (relation == FILES_UNKNOWN) return false;
    }
    if (ready) {
        /* An original still in place means the rename never happened.
         * A different file with the same tags is not ours to claim. */
        if (!installed) return relation == FILES_SAME;
        if (old->earlier && relation == FILES_DISTINCT) {
            ripper->leaving.number = number;
            ripper->leaving.original = *old;
        }
        bool kept = old->unread;
        *old = *ready;
        old->unread = kept;
    } else {
        /* Older logs have no measurements for a pending file. Keep it
         * available if reading the disc again fails. An original at the
         * very same path is no evidence of a replacement. */
        if (relation == FILES_SAME) return true;
        if (!old->earlier) {
            old->earlier = true;
            strcpy(old->path, path);
        }
    }
    ripper->before.ahead = true;
    return true;
}

/* Somebody can put the same album there themselves, from another player say, or just the songs that
 * we don't have. Then the folder has every song, and one that can't be ours, as at most the pending
 * song is ahead of the log. `leave` gets all that the folder has under the album's names. */
static bool album_is_theirs(const Ripper *ripper, const char *folder, const Album *names, bool pending_may_be_ours,
                            bool leave[TOC_MAX_TRACKS], bool *ok) {
    const DockFiles *files = &ripper->host->files;
    bool theirs = false;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        unsigned number = ripper->toc.track[i].number;
        if (ripper->toc.track[i].data) continue;
        leave[i] = track->done && !track->unread && in_folder(track->path, folder);
        if (!leave[i]) {
            char path[PATH_ROOM];
            if (!path_in(folder, names, &ripper->toc, i, path) || !logged_track(ripper, path, number, ok)) return false;
            if (track->earlier) {
                FileRelation relation = strcmp(track->path, path) == 0 ? FILES_SAME : files->compare(files->context, track->path, path);
                *ok = relation != FILES_UNKNOWN;
                if (!*ok) return false;
                leave[i] = relation == FILES_SAME;
            }
        }
        if (leave[i]) {
            if (!same_metadata(ripper, track, ok)) theirs = true;
            if (!*ok) return false;
        } else if (!pending_may_be_ours || number != ripper->before.pending) {
            theirs = true;
        }
    }
    return theirs;
}

/* That folder is theirs from now on. An old song of ours that has another name, or is elsewhere,
 * still makes way for its new copy. False if the card failed. */
static bool leave_album_to_them(Ripper *ripper, const bool leave[TOC_MAX_TRACKS]) {
    bool ok = true;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (leave[i]) memset(&ripper->track[i], 0, sizeof(ripper->track[i]));
    }
    if (ripper->leaving.original.path[0]) { /* we still have that one, and need it again */
        RippedTrack *track = &ripper->track[ripper->leaving.number - ripper->toc.first];
        if (logged_track(ripper, ripper->leaving.original.path, ripper->leaving.number, &ok)) {
            *track = ripper->leaving.original;
            track->done = track->unread = false;
            track->earlier = true;
        }
        ripper->leaving.original.path[0] = '\0';
    }
    if (!ripper->replacing) ripper->before.folder[0] = '\0';
    return ok;
}

/* Older logs only show a forced copy while some originals are waiting. */
static bool has_originals(const Ripper *ripper) {
    bool forced = ripper->replacing;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        forced = forced || (track->earlier && (!track->done || track->unread));
    }
    return forced;
}

typedef enum { LOG_FAILED, LOG_RESUME, LOG_COMPLETE } LogState;

/* Take over the tracks that an unfinished copy left, and any names that
 * somebody gave to a disc that says nothing about itself. */
static LogState read_log(Ripper *ripper, bool again) {
    const DockFiles *files = &ripper->host->files;
    char path[PATH_ROOM];
    log_path(ripper, path);
    if (!open_log(files, path)) {
        return files->identify(files->context, path, NULL) == FILE_MISSING ? LOG_RESUME : LOG_FAILED;
    }
    Album *saved = &ripper->before.album;
    RippedTrack ready = {0};
    uint64_t id = 0;
    unsigned listed = 0;
    bool complete = false, all_there = true, ok = true, not_yet = false, theirs = false;
    for (char *line; ok && (line = next_line(files)) != NULL;) {
        unsigned number, sectors, crc, v1, v2, peak, blocks, reread, doubtful, lost, first, count, high, low, metadata, gain;
        int loud, name = 0;
        char kind[12];
        if (strcmp(line, "complete") == 0) {
            complete = true;
        } else if (strncmp(line, "finishing ", 10u) == 0) {
            char value[10], level[9];
            if (sscanf(line, "finishing %9[+0-9. dB-] %8[0-9.]", value, level) == 2 &&
                strlen(value) == 9u && strlen(level) == 8u) {
                strcpy(ripper->album_gain, value);
                strcpy(ripper->album_peak, level);
            }
        } else if (strcmp(line, "forced") == 0) {
            ripper->forced = true;
        } else if (strcmp(line, "replacing") == 0) {
            ripper->replacing = true;
        } else if (strncmp(line, "check ", 6u) == 0) {
            ripper->before.twice = strncmp(line + 6, "twice", 5u) == 0;
            ripper->before.c2 = strstr(line, " c2") != NULL;
        } else if (ripper->replacing && strncmp(line, "target ", 7u) == 0) {
            read_name(&ripper->before.target, &ripper->toc, line + 7);
        } else if (strncmp(line, "folder ", 7u) == 0) {
            size_t length = strlen(line + 7);
            if (length < sizeof(ripper->folder)) { /* it was, when we wrote it */
                memcpy(ripper->folder, line + 7, length + 1u);
            }
        } else if (strncmp(line, "into ", 5u) == 0) {
            if (strlen(line + 5) < sizeof(ripper->before.into)) {
                strcpy(ripper->before.into, line + 5);
            }
        } else if (sscanf(line, "pending %u file %n", &number, &name) == 1 && name > 0) {
            if (number - ripper->toc.first < ripper->toc.count && strlen(line + name) < PATH_ROOM) {
                ripper->before.pending = number;
                strcpy(ripper->before.destination, line + name);
            }
        } else if (sscanf(line, "moved %u file %n", &number, &name) == 1 && name > 0) {
            if (number - ripper->toc.first < ripper->toc.count && strlen(line + name) < PATH_ROOM) {
                ripper->leaving.number = number;
                ripper->leaving.original = (RippedTrack){0};
                strcpy(ripper->leaving.original.path, line + name);
            }
        } else if (sscanf(line, "missing %u title %n", &number, &name) == 1 && name > 0) {
            unsigned i = number - ripper->toc.first;
            listed++;
            if (i < ripper->toc.count) {
                Name_Copy(saved->track[i].title, NAME_ROOM, line + name, NAME_ROOM);
            }
        } else if (sscanf(line, "kept %u", &number) == 1) {
            unsigned i = number - ripper->toc.first;
            if (i < ripper->toc.count && ripper->track[i].done) {
                ripper->track[i].unread = true;
            }
        } else if (sscanf(line, "previous %u file %n", &number, &name) == 1 && name > 0) {
            /* The original version 1 record has no measurements. It still
             * identifies the old file to retire once its replacement is safe. */
            unsigned i = number - ripper->toc.first;
            listed++;
            if (i < ripper->toc.count && !ripper->toc.track[i].data && strlen(line + name) < PATH_ROOM &&
                logged_track(ripper, line + name, number, &ok)) {
                ripper->track[i].earlier = true;
                strcpy(ripper->track[i].path, line + name);
            }
        } else if (sscanf(line, "metadata %u %x %x %x", &number, &metadata, &gain, &peak) == 4) {
            unsigned i = number - ripper->toc.first;
            if (i < ripper->toc.count && ripper->track[i].done) {
                ripper->track[i].has_metadata_crc = true;
                ripper->track[i].metadata_crc = (FlacMetadataCrc){ .fixed = metadata, .gain = gain, .peak = peak };
            }
        } else if (sscanf(line, "split %u %u %x %u %x", &number, &first, &gain, &count, &peak) == 5) {
            unsigned i = number - ripper->toc.first;
            if (i < ripper->toc.count && ripper->track[i].has_metadata_crc) {
                FlacMetadataCrc *crc = &ripper->track[i].metadata_crc;
                crc->gain_split = (FlacTagSplit){ .first = first, .tail = gain };
                crc->peak_split = (FlacTagSplit){ .first = count, .tail = peak };
            }
        } else if (sscanf(line, "identity %u %x %x", &number, &high, &low) == 3) {
            unsigned i = number - ripper->toc.first;
            if (i < ripper->toc.count && ripper->track[i].done) {
                ripper->track[i].file_id = (uint64_t)high << 32 | low;
            }
        } else if (strcmp(line, "install none") == 0) { /* cancels an earlier record */
            not_yet = true;
            ready.done = false;
            id = 0;
        } else if (ready.done && sscanf(line, "install %x %x", &high, &low) == 2) {
            id = (uint64_t)high << 32 | low;
            if (sscanf(line, "install %*x %*x metadata %x %x %x", &metadata, &gain, &peak) == 3) {
                ready.has_metadata_crc = true;
                ready.metadata_crc = (FlacMetadataCrc){ .fixed = metadata, .gain = gain, .peak = peak };
            }
        } else if (sscanf(line, "spot %u %u %u", &number, &first, &count) == 3 ||
                   (sscanf(line, "original spot %u %u %u", &number, &first, &count) == 3 && number == ripper->leaving.number) ||
                   (ready.done && sscanf(line, "ready spot %u %u %u", &number, &first, &count) == 3 && number == ripper->before.pending)) {
            unsigned i = number - ripper->toc.first;
            if (i >= ripper->toc.count) continue;
            RippedTrack *track = line[0] == 'r' ? &ready : line[0] == 'o' ? &ripper->leaving.original : &ripper->track[i];
            if (track->earlier && first < ripper->toc.track[i].sectors &&
                count > 0u && count <= ripper->toc.track[i].sectors - first) {
                ReaderReport *report = &track->report;
                if (report->spots < READER_SPOTS) {
                    report->spot[report->spots].first = first;
                    report->spot[report->spots++].count = count;
                }
            }
        } else if (sscanf(line, "%11[a-z] %u sectors %u crc %x ar1 %x ar2 %x peak %u loud %d blocks %u reread %u doubtful %u lost %u file %n",
                          kind, &number, &sectors, &crc, &v1, &v2, &peak, &loud, &blocks, &reread, &doubtful, &lost, &name) == 12 && name > 0) {
            unsigned i = number - ripper->toc.first;
            bool pending = strcmp(kind, "ready") == 0 && number == ripper->before.pending && strcmp(line + name, ripper->before.destination) == 0;
            bool original = strcmp(kind, "original") == 0 && number == ripper->leaving.number &&
                            strcmp(line + name, ripper->leaving.original.path) == 0;
            bool logged = strcmp(kind, "track") == 0 || strcmp(kind, "previous") == 0;
            listed += logged;
            if (i < ripper->toc.count && !ripper->toc.track[i].data && sectors == ripper->toc.track[i].sectors &&
                strlen(line + name) < PATH_ROOM && (pending || original || (logged && logged_track(ripper, line + name, number, &ok)))) {
                RippedTrack *track = pending ? &ready : original ? &ripper->leaving.original : &ripper->track[i];
                *track = (RippedTrack){ .done = pending || strcmp(kind, "track") == 0, .earlier = true, .crc = crc, .v1 = v1, .v2 = v2, .peak = (uint16_t)peak,
                                        .lufs = (float)loud / 100.0f, .blocks = blocks,
                                        .report = { .reread = reread, .doubtful = doubtful, .lost = lost } };
                strcpy(track->path, line + name);
            }
        } else {
            read_name(saved, &ripper->toc, line);
        }
    }
    if (!files->close(s_log.file) || !s_log.ok || !ok) return LOG_FAILED;
    if (s_log.damaged && listed < ripper->toc.audio_tracks) {
        /* The line of a song is gone, so its file could be anybody's. Leave this album
         * alone and start over: that gets a folder of its own. */
        memset(ripper->track, 0, sizeof(ripper->track));
        memset(&ripper->before, 0, sizeof(ripper->before));
        memset(&ripper->leaving, 0, sizeof(ripper->leaving));
        ripper->folder[0] = '\0';
        ripper->replacing = false;
        ripper->forced = false;
        ripper->album_gain[0] = '\0';
        return LOG_RESUME;
    }
    if (saved->artist[0]) strcpy(ripper->status.artist, saved->artist);
    if (saved->title[0]) strcpy(ripper->status.album, saved->title);
    strcpy(ripper->before.folder, ripper->folder);
    if (complete || ripper->before.pending || ripper->replacing) ripper->album_gain[0] = '\0';
    ripper->forced = !complete && (ripper->forced || has_originals(ripper));
    not_yet = not_yet && !id;
    bool installed = false;
    if (id) {
        uint64_t there = 0;
        if (files->identify(files->context, ripper->before.destination, &there) == FILE_UNKNOWN) return LOG_FAILED;
        installed = there == id && logged_track(ripper, ready.path, ripper->before.pending, &ok) &&
                    same_metadata(ripper, &ready, &ok);
        if (!ok) return LOG_FAILED;
    }
    /* The checkpoint before the final log has no pending song. Someone
     * can still fill in a missing song or replace the album at that point. */
    const char *folder = ripper->replacing ? ripper->before.into : ripper->folder;
    if (folder[0] && (!complete || !again)) {
        bool leave[TOC_MAX_TRACKS] = { false };
        bool may_be_ours = installed || (!ready.done && !not_yet); /* older logs */
        theirs = album_is_theirs(ripper, folder, ripper->replacing ? &ripper->before.target : saved, may_be_ours, leave, &ok);
        if (!ok) return LOG_FAILED;
        if (theirs && !again && !ripper->forced) return LOG_COMPLETE;
        if (theirs && !leave_album_to_them(ripper, leave)) return LOG_FAILED;
    }
    bool some_there = false, known = true;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        some_there = some_there || ripper->track[i].earlier;
        all_there = all_there && (ripper->toc.track[i].data || ripper->track[i].done);
        known = known && (ripper->toc.track[i].data || ripper->track[i].done || saved->track[i].title[0]);
    }
    if (!all_there || theirs) ripper->album_gain[0] = '\0';
    ripper->before.finished = complete && known;
    if (theirs) {
        /* An in-place replacement has the same folder in both fields.
         * Keep before.folder for rollback, but choose a new destination. */
        ripper->before.into[0] = ripper->folder[0] = '\0';
    } else if (ripper->before.pending) {
        if (!not_yet && !recover_install(ripper, ready.done ? &ready : NULL, installed)) return LOG_FAILED;
        if (!ripper->before.ahead && (ripper->replacing || !some_there)) {
            /* Nothing was saved there yet. The names may be better by now. */
            remove_if_empty(files, folder);
            if (ripper->replacing) ripper->before.into[0] = '\0';
            else ripper->folder[0] = '\0';
        }
    }
    /* We go on with these, even if their tags have changed since: another program can have been there,
     * or a cut left some with the gain of an album that lacked a song. The next log has to say so,
     * or the album would seem to be somebody else's as soon as it is whole. */
    bool keeps_tracks = !(complete && all_there) && !(again && ripper->before.finished);
    if (keeps_tracks) {
        for (unsigned i = 0; i < ripper->toc.count; i++) {
            RippedTrack *track = &ripper->track[i];
            if (track->done && !take_metadata(files, track->path, track, 0)) return LOG_FAILED;
        }
    }
    /* A forced copy with no pending song can still be rolling back its
     * kept songs. Before the first install a fresh lookup takes priority,
     * but a failed lookup shouldn't discard the names we already found. */
    const Album *target = &ripper->before.target;
    if (ripper->replacing && target->artist[0] && target->title[0] &&
        (ripper->before.into[0] || ripper->album.source == NAMES_NONE)) {
        ripper->album = *target;
    }
    bool goes_on = keeps_tracks && (some_there || ripper->before.ahead) && !ripper->replacing;
    bool named = ripper->album.source == NAMES_NONE && saved->source != NAMES_NONE;
    if ((goes_on || named) && saved->artist[0] && saved->title[0]) {
        keep_names(ripper);
    }
    return complete && all_there ? LOG_COMPLETE : LOG_RESUME;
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

static const char *const *tags_for(const Ripper *ripper, unsigned index, bool album_only) {
    static Tags tags;
    const Album *album = &ripper->album;
    const char *artist = album->track[index].artist[0] ? album->track[index].artist : album->artist;
    tags.count = 0;
    /* Filled in when the disc is done. These come first so the encoder and
     * CopyNamed can keep both values within a single sector. */
    add_tag(&tags, "REPLAYGAIN_ALBUM_GAIN=+00.00 dB");
    add_tag(&tags, "REPLAYGAIN_ALBUM_PEAK=0.000000");
    add_tag(&tags, "TITLE=%s", album->track[index].title);
    add_tag(&tags, "ARTIST=%s", artist);
    add_tag(&tags, "ALBUM=%s", album->title);
    add_tag(&tags, "ALBUMARTIST=%s", album->artist);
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
    if (album_only) return tags.line;
    add_tag(&tags, "TRACKNUMBER=%u", ripper->toc.track[index].number);
    add_tag(&tags, "TRACKTOTAL=%u", ripper->status.tracks);
    /* Filled in once they are known. */
    add_tag(&tags, "REPLAYGAIN_TRACK_GAIN=+00.00 dB");
    add_tag(&tags, "REPLAYGAIN_TRACK_PEAK=0.000000");
    add_tag(&tags, "MUSICBRAINZ_DISCID=%s", ripper->ids.musicbrainz);
    if (ripper->toc.track[index].pre_emphasis) {
        add_tag(&tags, "PRE_EMPHASIS=1");
    }
    add_tag(&tags, "ENCODEDBY=Nuno Disc Ripper");
    return tags.line;
}

/* A file from an earlier copy may have lost these tags to another program. */
static bool patch_gain(const DockFiles *files, const char *path, const char *scope, const char *gain, const char *level, bool earlier) {
    char name[32];
    snprintf(name, sizeof(name), "REPLAYGAIN_%s_GAIN", scope);
    TagResult result = FlacWriter_PatchTag(files, path, name, gain);
    if (result == TAG_FAILED || (result == TAG_ABSENT && !earlier)) {
        return false;
    }
    snprintf(name, sizeof(name), "REPLAYGAIN_%s_PEAK", scope);
    result = FlacWriter_PatchTag(files, path, name, level);
    return result == TAG_CHANGED || (result == TAG_ABSENT && earlier);
}

static RipResult why_card_failed(const Ripper *ripper) {
    return ripper->host->files.free_bytes(ripper->host->files.context) < SPARE_BYTES ? RIP_CARD_FULL : RIP_CARD_FAILED;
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

/* A matching disc ID and number alone don't give us a claim on somebody's
 * other copy. Replace only a logged file (including its FAT aliases) or
 * the one destination that could have been installed ahead of the log. */
static TrackMatch check_replacement(const Ripper *ripper, unsigned index, const char *path, const RippedTrack *old) {
    const DockFiles *files = &ripper->host->files;
    unsigned number = ripper->toc.track[index].number;
    bool pending = ripper->before.ahead && number == ripper->before.pending && strcmp(path, ripper->before.destination) == 0;
    if (!pending) {
        if (!old->earlier) return TRACK_OTHER;
        if (strcmp(path, old->path) != 0) {
            FileRelation relation = files->compare(files->context, old->path, path);
            if (relation == FILES_UNKNOWN) return TRACK_ERROR;
            if (relation == FILES_DISTINCT) return TRACK_OTHER;
        }
    }
    return FlacWriter_CheckTrack(files, path, ripper->ids.musicbrainz, number);
}

/* Removes the old file of a song that is safe elsewhere, and its folder with the last
 * one. The log names it until then, so that a copy that is cut short in between can
 * finish this later. False if a song that was moved is still in both places. */
static bool leave_behind(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    const char *old = ripper->leaving.original.path;
    if (!old[0]) {
        return true;
    }
    const RippedTrack *track = &ripper->track[ripper->leaving.number - ripper->toc.first];
    FileRelation relation = files->compare(files->context, old, track->path);
    if (track->done && relation == FILES_UNKNOWN && files->identify(files->context, old, NULL) != FILE_MISSING) {
        return false; /* unable to confirm which file to retire */
    }
    if (track->done && relation == FILES_DISTINCT) {
        TrackMatch match = FlacWriter_CheckTrack(files, old, ripper->ids.musicbrainz, ripper->leaving.number);
        if (match == TRACK_ERROR) return false;
        if (match == TRACK_MATCH) {
            files->remove(files->context, old);
            if (files->identify(files->context, old, NULL) != FILE_MISSING) return false;
        }
    }
    char folder[PATH_ROOM];
    strcpy(folder, old);
    char *end = strrchr(folder, '/');
    if (end) {
        *end = '\0';
        remove_if_empty(files, folder);
    }
    ripper->leaving.original.path[0] = '\0';
    return true;
}

/* Unreadable means just this song if the reader calls it dead, and otherwise that the
 * drive won't read any. Unless it works out, the track is left as it was. */
static RipResult rip_track(Ripper *ripper, unsigned index) {
    static RippedTrack before;
    const DockFiles *files = &ripper->host->files;
    const TocTrack *place = &ripper->toc.track[index];
    RippedTrack *track = &ripper->track[index];

    ripper->status.track = place->number;
    Name_Copy(ripper->status.title, sizeof(ripper->status.title), ripper->album.track[index].title, NAME_ROOM);

    Reader_Track(&ripper->reader, place->start, place->sectors);
    if (ripper->reader.dead) {
        return RIP_UNREADABLE; /* it has stopped the drive too often */
    }
    before = *track;
    memset(track, 0, sizeof(*track));
    if (!track_path(ripper, index, track->path)) {
        *track = before;
        return RIP_CARD_FAILED;
    }
    if (!Files_MakeWayFor(files, track->path) ||
        !FlacWriter_Open(&ripper->writer, files, PART_FILE, (uint64_t)place->sectors * SECTOR_SAMPLES, tags_for(ripper, index, false))) {
        *track = before;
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
    bool saved = FlacWriter_Close(&ripper->writer), installing = false;
    if (result == RIP_DONE && !ripper->reader.have_audio) {
        ripper->reader.dead = true;
        result = RIP_UNREADABLE;
    }
    if (result == RIP_DONE && !saved) {
        result = why_card_failed(ripper);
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
        ripper->status.doubtful += track->report.doubtful;
        char gain[10], level[9];
        Loudness_Format(track->lufs, track->peak, gain, level);
        FileStatus destination = files->identify(files->context, track->path, NULL);
        bool replace = destination == FILE_PRESENT;
        installing = destination != FILE_UNKNOWN &&
                     (!replace || check_replacement(ripper, index, track->path, &before) == TRACK_MATCH) &&
                     patch_gain(files, PART_FILE, "TRACK", gain, level, false) &&
                     prepare_install(ripper, index);
        track->done = installing && files->rename(files->context, PART_FILE, track->path, replace);
        if (track->done) {
            ripper->replacing = false;
            Loudness_Merge(&ripper->album_heard, &ripper->heard);
            /* An earlier copy under another name. On FAT that can be the
             * same file, if only the capitals differ. */
            if (before.path[0] && strcmp(before.path, track->path) != 0 &&
                files->compare(files->context, before.path, track->path) != FILES_SAME) {
                ripper->leaving.number = place->number;
                ripper->leaving.original = before;
            }
        }
        if (!track->done || !write_log(ripper, false, NULL) || !leave_behind(ripper)) {
            result = why_card_failed(ripper);
        }
    }
    if (!track->done) {
        if (!installing) files->remove(files->context, PART_FILE); /* else the next copy settles it */
        *track = before;
    }
    return result;
}

/* A song that is there already, from an earlier copy. */
static void count_in(Ripper *ripper, const RippedTrack *track) {
    Loudness_MergeFlat(&ripper->album_heard, track->lufs, track->blocks);
    ripper->status.doubtful += track->report.doubtful;
}

/* Goes on without a song that cannot be read. An earlier copy of it stays. */
static bool leave_out(Ripper *ripper, unsigned index, const uint32_t left[2]) {
    RippedTrack *track = &ripper->track[index];
    for (unsigned phase = 0; phase < 2u; phase++) {
        uint32_t whole = left[phase] ? ripper->toc.track[index].sectors : 0u;
        uint32_t rest = whole - (left[phase] - ripper->left_in[phase]);
        ripper->left_in[phase] -= rest;
        ripper->work_done += rest;
    }
    track->unread = true;
    if (track->earlier) {
        if (!take_metadata(&ripper->host->files, track->path, track, 0)) return false;
        track->done = true;
        count_in(ripper, track);
        /* An older log can name both an original with measurements and
         * an unmeasured install. Keep the original on a failed reread.
         * Record the redundant copy before retiring it, even on rollback. */
        if (ripper->before.ahead && ripper->toc.track[index].number == ripper->before.pending &&
            strcmp(track->path, ripper->before.destination) != 0) {
            ripper->leaving.number = ripper->before.pending;
            ripper->leaving.original = (RippedTrack){0};
            strcpy(ripper->leaving.original.path, ripper->before.destination);
        }
    }
    return write_log(ripper, false, NULL) && leave_behind(ripper);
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
    Album_Complete(&ripper->album, &ripper->toc);
}

/* Check every destination before writing any music. On resume a finished
 * FLAC can be ahead of its log if power failed between the two renames. */
typedef enum { FOLDER_ERROR, FOLDER_TAKEN, FOLDER_FREE } FolderStatus;

static FolderStatus check_folder(const Ripper *ripper, bool resume) {
    const DockFiles *files = &ripper->host->files;
    char path[PATH_ROOM];
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        if (ripper->toc.track[i].data || (track->done && (!track->unread || in_folder(track->path, ripper->folder)))) {
            continue;
        }
        if (!track_path(ripper, i, path)) return FOLDER_ERROR;
        FileStatus status = files->identify(files->context, path, NULL);
        if (status == FILE_UNKNOWN) return FOLDER_ERROR;
        if (status == FILE_PRESENT) {
            TrackMatch match = resume ? check_replacement(ripper, i, path, track) : TRACK_OTHER;
            if (match == TRACK_ERROR) return FOLDER_ERROR;
            if (match == TRACK_OTHER) return FOLDER_TAKEN;
        }
    }
    return FOLDER_FREE;
}

/* `there` if one of them has the whole album already, from somebody else. */
static bool choose_folder(Ripper *ripper, bool *there) {
    const Album *old = &ripper->before.album;
    bool renamed = ripper->replacing && (strcmp(old->title, ripper->album.title) || strcmp(old->artist, ripper->album.artist) ||
                                         old->disc != ripper->album.disc || old->discs != ripper->album.discs);
    /* A forced copy already chose its folder before the first install.
     * Reconstruct it from the saved names. A conflict here must stop the
     * copy before we can strand a file in a different folder. */
    if (ripper->replacing && ripper->before.into[0]) {
        bool found = !renamed && strcmp(ripper->folder, ripper->before.into) == 0;
        for (unsigned copy = 1; !found && copy <= SAME_NAME_MAX; copy++) {
            Album_Folder(&ripper->album, copy, ripper->folder);
            found = strcmp(ripper->folder, ripper->before.into) == 0;
        }
        if (!found) return false;
        /* Older logs recorded only "into". At most the next song in
         * copy order could already have reached that folder. */
        if (!ripper->before.pending) {
            unsigned next = next_install(ripper);
            if (next < ripper->toc.count) {
                ripper->before.pending = ripper->toc.track[next].number;
                if (!track_path(ripper, next, ripper->before.destination) || !recover_install(ripper, NULL, false)) return false;
            }
        }
        return check_folder(ripper, true) == FOLDER_FREE;
    }
    if (ripper->folder[0] && !renamed) {
        FolderStatus status = check_folder(ripper, true);
        if (status != FOLDER_TAKEN) return status == FOLDER_FREE;
        /* Don't split a partially copied album across two folders. */
        if (ripper->before.ahead) return false;
        for (unsigned i = 0; i < ripper->toc.count; i++) {
            /* Songs that a fresh copy keeps come along to its folder. */
            if (ripper->track[i].done && !(ripper->replacing && ripper->track[i].unread)) {
                return false;
            }
        }
    }
    for (unsigned copy = 1; copy <= SAME_NAME_MAX; copy++) {
        Album_Folder(&ripper->album, copy, ripper->folder);
        /* Different names can have the same spelling on FAT. Keep the old
         * files distinct until we know which of them must come along. */
        if (renamed && strcasecmp(ripper->folder, ripper->before.folder) == 0) continue;
        FolderStatus status = check_folder(ripper, false);
        if (status != FOLDER_TAKEN) return status == FOLDER_FREE;
        if (!ripper->forced) {
            bool leave[TOC_MAX_TRACKS] = { false }, ok = true;
            *there = album_is_theirs(ripper, ripper->folder, &ripper->album, false, leave, &ok);
            if (*there || !ok) return ok;
        }
    }
    return false;
}

/* An older song can still be in the previous album's folder, even after
 * several restarts. Keep its audio, and give it the new album's tags too.
 * Leave the original in place until the new file and log are both saved. */
static bool bring_along(Ripper *ripper, unsigned index) {
    RippedTrack *track = &ripper->track[index];
    if (in_folder(track->path, ripper->folder)) return true;
    const DockFiles *files = &ripper->host->files;
    char target[PATH_ROOM];
    unsigned number = ripper->toc.track[index].number;
    if (!track_path(ripper, index, target)) return false;
    FileStatus destination = files->identify(files->context, target, NULL);
    bool exists = destination == FILE_PRESENT;
    if (destination == FILE_UNKNOWN || (exists && check_replacement(ripper, index, target, track) != TRACK_MATCH) ||
        !FlacWriter_CopyNamed(&ripper->writer, files, track->path, PART_FILE, tags_for(ripper, index, true)) ||
        !FlacWriter_IsTrack(files, PART_FILE, ripper->ids.musicbrainz, number)) {
        files->remove(files->context, PART_FILE);
        return false;
    }
    RippedTrack original = *track;
    strcpy(track->path, target);
    bool installing = prepare_install(ripper, index);
    if (!installing || !files->rename(files->context, PART_FILE, target, exists)) {
        if (!installing) files->remove(files->context, PART_FILE); /* else the next copy settles it */
        *track = original;
        return false;
    }
    ripper->leaving.number = number;
    ripper->leaving.original = original;
    if (!write_log(ripper, false, NULL)) return false;
    if (!leave_behind(ripper)) {
        /* A read-only original must not silently leave two albums. Keep the
         * unfinished log pointing at it so the move can be retried. */
        RippedTrack installed = *track;
        *track = original;
        ripper->leaving.original.path[0] = '\0';
        if (files->compare(files->context, original.path, target) == FILES_DISTINCT &&
            FlacWriter_IsTrack(files, original.path, ripper->ids.musicbrainz, number) &&
            write_log(ripper, false, &installed)) files->remove(files->context, target);
        return false;
    }
    return true;
}

static void show_album(Ripper *ripper) {
    Name_Copy(ripper->status.album, sizeof(ripper->status.album), ripper->album.title, NAME_ROOM);
    Name_Copy(ripper->status.artist, sizeof(ripper->status.artist), ripper->album.artist, NAME_ROOM);
}

/* No copy starts now, so what a stopped one left has to go here. */
static RipResult already_there(const Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    if (files->exists(files->context, PART_FILE)) files->remove(files->context, PART_FILE);
    return RIP_ALREADY_THERE;
}

static RipResult run(Ripper *ripper, bool again) {
    const RipHost *host = ripper->host;
    MmcResult contents = MMC_REFUSED;
    for (unsigned i = 0; i < 3u && contents == MMC_REFUSED; i++) {
        contents = Mmc_ReadToc(host->drive, &ripper->toc);
    }
    if (contents != MMC_OK) {
        return contents == MMC_GONE ? RIP_DRIVE_GONE : RIP_UNREADABLE;
    }
    if (ripper->toc.audio_tracks == 0u) {
        return RIP_NO_AUDIO;
    }
    Toc_Identify(&ripper->toc, &ripper->ids);
    find_names(ripper);
    show_album(ripper);
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (!ripper->toc.track[i].data) {
            ripper->status.tracks = ripper->toc.track[i].number; /* the last one with music */
        }
    }

    if (!settle_log(&host->files, again) || !settle_song(&host->files, again)) return RIP_CARD_FAILED;
    LogState log = read_log(ripper, again);
    if (log == LOG_FAILED) return RIP_CARD_FAILED;
    if (log == LOG_COMPLETE && !again) {
        return already_there(ripper);
    }
    /* A copy that was interrupted goes on, even one that somebody insisted on. */
    ripper->forced = ripper->forced || again;
    show_album(ripper);
    if (again && ripper->before.finished) {
        ripper->replacing = true;
        for (unsigned i = 0; i < ripper->toc.count; i++) {
            ripper->track[i].done = false;
        }
    }
    /* The disc may have been unknown the first time. */
    bool there = false;
    if (!choose_folder(ripper, &there)) {
        return RIP_CARD_FAILED;
    }
    if (there) {
        return already_there(ripper);
    }
    if (ripper->before.ahead) {
        unsigned i = ripper->before.pending - ripper->toc.first;
        char path[PATH_ROOM];
        if (!track_path(ripper, i, path) || strcmp(path, ripper->before.destination) != 0) return RIP_CARD_FAILED;
        if (ripper->track[i].done && !ripper->track[i].unread) ripper->replacing = false;
    }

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

    uint32_t sectors = 0;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->track[i].done) {
            count_in(ripper, &ripper->track[i]);
        } else {
            sectors += ripper->toc.track[i].sectors;
        }
    }
    /* A USB reset can leave the last incomplete file on the card. Reclaim it
     * before checking whether there is room to start that track over. */
    if (host->files.exists(host->files.context, PART_FILE)) {
        host->files.remove(host->files.context, PART_FILE);
        if (host->files.exists(host->files.context, PART_FILE)) {
            return RIP_CARD_FAILED;
        }
    }
    /* The same goes for an old file that a song had just left. */
    if (!leave_behind(ripper)) {
        return RIP_CARD_FAILED;
    }
    if (host->files.free_bytes(host->files.context) < (uint64_t)sectors * SECTOR_BYTES + SPARE_BYTES) {
        return RIP_CARD_FULL;
    }
    if (!write_log(ripper, false, NULL)) { /* claims the folder, before there is anything in it */
        return why_card_failed(ripper);
    }
    ripper->left_in[0] = ripper->settings.twice ? sectors : 0u;
    ripper->left_in[1] = sectors;
    ripper->work_total = (uint64_t)ripper->left_in[0] + sectors;

    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->toc.track[i].data || ripper->track[i].done) {
            continue;
        }
        const uint32_t left[2] = { ripper->left_in[0], ripper->left_in[1] };
        RipResult result = rip_track(ripper, i);
        if (result == RIP_UNREADABLE && ripper->reader.dead) {
            if (!leave_out(ripper, i, left)) {
                return why_card_failed(ripper);
            }
        } else if (result != RIP_DONE) {
            return result;
        }
    }

    bool got_some = false, kept_some = false;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        ripper->status.unread += track->unread;
        got_some = got_some || (track->done && !track->unread);
        /* If that folder is somebody else's now, there is no old album to go back to. The log stays
         * unfinished, and the next copy goes on. */
        kept_some = kept_some || (track->done && track->unread && (ripper->replacing || in_folder(track->path, ripper->before.folder)));
    }
    if (!got_some) { /* not one song, so all is as it was */
        remove_if_empty(&host->files, ripper->folder);
        if (kept_some) {
            keep_names(ripper);
            ripper->settings.twice = ripper->before.twice;
            ripper->reader.c2 = ripper->before.c2;
            strcpy(ripper->folder, ripper->before.folder);
            show_album(ripper);
            if (!write_log(ripper, true, NULL)) {
                return why_card_failed(ripper);
            }
        }
        return RIP_UNREADABLE;
    }

    ripper->status.stage = RIP_STAGE_FINISHING;
    (void)tell(ripper);
    /* Finish every move before patching tags. The last checkpoint then
     * records the album gain and peak before either can change. */
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        if (track->done && track->unread && !bring_along(ripper, i)) return why_card_failed(ripper);
    }
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        const RippedTrack *track = &ripper->track[i];
        if (track->done && !patch_gain(&host->files, track->path, "ALBUM", ripper->album_gain, ripper->album_peak, track->earlier)) {
            return why_card_failed(ripper);
        }
    }
    if (ripper->before.folder[0] && strcmp(ripper->before.folder, ripper->folder) != 0) {
        remove_if_empty(&host->files, ripper->before.folder);
    }
    if (!write_log(ripper, true, NULL)) {
        return why_card_failed(ripper);
    }
    return ripper->status.unread ? RIP_PARTLY : RIP_DONE;
}

/* "Songs 3, 5 and 7 can't be read." It has to fit two lines of the player's screen. */
static void say_unread(Ripper *ripper) {
    char *message = ripper->status.message;
    const size_t room = sizeof(ripper->status.message);
    unsigned unread = ripper->status.unread, said = 0u, kept = 0u;
    size_t n = 0u;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        kept += ripper->track[i].unread && ripper->track[i].done;
    }
    if (unread > (kept ? 1u : 5u)) {
        n = (size_t)snprintf(message, room, "%u songs", unread);
    } else {
        for (unsigned i = 0; i < ripper->toc.count; i++) {
            if (ripper->track[i].unread) {
                const char *before = said > 0u ? (said + 1u == unread ? " and " : ", ") : unread == 1u ? "Song " : "Songs ";
                n += (size_t)snprintf(message + n, room - n, "%s%u", before, ripper->toc.track[i].number);
                said++;
            }
        }
    }
    snprintf(message + n, room - n, " can't be read.%s", kept == 0u ? "" : kept == 1u ? " Old copy kept." : " Old copies kept.");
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
    if (result == RIP_PARTLY) {
        say_unread(ripper);
    }
    (void)host->report(host->context, &ripper->status);
    return result;
}

const char *RipResult_Text(RipResult result) {
    switch (result) {
        case RIP_DONE:          return "Done";
        case RIP_PARTLY:        return "Some songs can't be read";
        case RIP_ALREADY_THERE: return "Already on this nuno";
        case RIP_NO_AUDIO:      return "Not a music CD";
        case RIP_UNREADABLE:    return "Can't read this disc";
        case RIP_CARD_FULL:     return "The card is full";
        case RIP_CARD_FAILED:   return "Can't write to the card";
        case RIP_DRIVE_GONE:    return "The CD drive stopped";
        case RIP_STOPPED:       return "Stopped";
    }
    return "";
}
