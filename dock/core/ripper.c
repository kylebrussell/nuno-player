#include "ripper.h"

#include "names_db.h"
#include "offsets.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SPARE_BYTES   (4u * 1024u * 1024u)
#define SAME_NAME_MAX 20u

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

static bool write_log(Ripper *ripper, bool complete) {
    const DockFiles *files = &ripper->host->files;
    const Toc *toc = &ripper->toc;
    char path[PATH_ROOM], fresh[PATH_ROOM];
    log_path(ripper, path);
    snprintf(fresh, sizeof(fresh), LOG_FOLDER "/new.tmp");
    DockFile *file = Files_MakeWayFor(files, path) ? files->open(files->context, fresh, true) : NULL;
    if (!file) {
        return false;
    }

    static const char *const sources[] = { "none", "cd-text", "database", "user" };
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
    ok = ok && put_line(files, file, "first %u", toc->first) &&
         put_line(files, file, "drive %s %s %s", ripper->identity.vendor, ripper->identity.model, ripper->identity.revision) &&
         put_line(files, file, "offset %d%s", (int)ripper->reader.offset, ripper->settings.offset_known ? "" : " unknown") &&
         put_line(files, file, "check %s%s", ripper->settings.twice ? "twice" : "once", ripper->reader.c2 ? " c2" : "") &&
         put_line(files, file, "names %s", sources[ripper->album.source]) &&
         put_line(files, file, "artist %s", ripper->album.artist) && put_line(files, file, "album %s", ripper->album.title) &&
         put_line(files, file, "folder %s", ripper->folder);
    for (unsigned i = 0; i < toc->count && ok; i++) {
        const RippedTrack *track = &ripper->track[i];
        if (!track->done) {
            /* Keep the previous name across an interrupted forced re-copy.
             * It still belongs to us, but must not be counted as finished. */
            if (track->path[0]) {
                ok = put_line(files, file, "previous %u file %s", toc->track[i].number, track->path);
            }
            continue;
        }
        ok = put_line(files, file, "track %u sectors %u crc %08x ar1 %08x ar2 %08x peak %u loud %d blocks %u reread %u doubtful %u lost %u file %s",
                      toc->track[i].number, (unsigned)toc->track[i].sectors, (unsigned)track->crc, (unsigned)track->v1, (unsigned)track->v2,
                      track->peak, (int)lroundf(track->lufs * 100.0f), (unsigned)track->blocks, (unsigned)track->report.reread,
                      (unsigned)track->report.doubtful, (unsigned)track->report.lost, track->path);
        for (unsigned s = 0; ok && s < track->report.spots && s < READER_SPOTS; s++) {
            ok = put_line(files, file, "spot %u %u %u", toc->track[i].number, (unsigned)track->report.spot[s].first,
                          (unsigned)track->report.spot[s].count);
        }
    }
    ok = ok && (!complete || put_line(files, file, "complete"));
    ok = files->close(file) && ok;
    return ok && files->rename(files->context, fresh, path, true);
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

/* Takes over the tracks that an earlier, unfinished copy left, and the names that
 * somebody gave to a disc that says nothing about itself. Returns true if the whole
 * disc is there. The status then has the names that it has there. */
static bool read_log(Ripper *ripper) {
    const DockFiles *files = &ripper->host->files;
    char path[PATH_ROOM], line[LOG_LINE_ROOM];
    log_path(ripper, path);
    DockFile *file = files->open(files->context, path, false);
    if (!file) {
        return false;
    }
    bool complete = false, all_there = true, more = true, named = false;
    size_t held = 0;
    while (more) {
        size_t got = 0;
        more = files->read(file, line + held, sizeof(line) - 1u - held, &got) && got > 0u;
        held += got;
        line[held] = '\0';
        char *end = strchr(line, '\n');
        if (!end && held == sizeof(line) - 1u) {
            break;
        }
        while (end) {
            *end = '\0';
            unsigned number, sectors, crc, v1, v2, peak, blocks, reread, doubtful, lost, first, count;
            int loud, name = 0;
            if (strcmp(line, "complete") == 0) {
                complete = true;
            } else if (strncmp(line, "names ", 6u) == 0) {
                named = ripper->album.source == NAMES_NONE && strcmp(line + 6, "none") != 0;
            } else if (strncmp(line, "artist ", 7u) == 0) {
                Name_Copy(ripper->status.artist, sizeof(ripper->status.artist), line + 7, NAME_ROOM);
            } else if (strncmp(line, "album ", 6u) == 0) {
                Name_Copy(ripper->status.album, sizeof(ripper->status.album), line + 6, NAME_ROOM);
            } else if (strncmp(line, "folder ", 7u) == 0) {
                size_t length = strlen(line + 7);
                if (length < sizeof(ripper->folder)) { /* it was, when we wrote it */
                    memcpy(ripper->folder, line + 7, length + 1u);
                }
            } else if (sscanf(line, "previous %u file %n", &number, &name) == 1 && name > 0) {
                unsigned i = number - ripper->toc.first;
                if (i < ripper->toc.count && strlen(line + name) < PATH_ROOM &&
                    FlacWriter_IsTrack(files, line + name, ripper->ids.musicbrainz, number)) {
                    strcpy(ripper->track[i].path, line + name);
                    if (named) {
                        title_from_path(ripper->album.track[i].title, line + name);
                    }
                }
            } else if (sscanf(line, "spot %u %u %u", &number, &first, &count) == 3) {
                unsigned i = number - ripper->toc.first;
                if (i < ripper->toc.count && ripper->track[i].done && first < ripper->toc.track[i].sectors &&
                    count > 0u && count <= ripper->toc.track[i].sectors - first) {
                    ReaderReport *report = &ripper->track[i].report;
                    if (report->spots < READER_SPOTS) {
                        report->spot[report->spots].first = first;
                        report->spot[report->spots++].count = count;
                    }
                }
            } else if (sscanf(line, "track %u sectors %u crc %x ar1 %x ar2 %x peak %u loud %d blocks %u reread %u doubtful %u lost %u file %n",
                              &number, &sectors, &crc, &v1, &v2, &peak, &loud, &blocks, &reread, &doubtful, &lost, &name) == 11 && name > 0) {
                unsigned i = number - ripper->toc.first;
                if (number >= ripper->toc.first && i < ripper->toc.count && sectors == ripper->toc.track[i].sectors &&
                    strlen(line + name) < PATH_ROOM && FlacWriter_IsTrack(files, line + name, ripper->ids.musicbrainz, number)) {
                    RippedTrack *track = &ripper->track[i];
                    *track = (RippedTrack){ .done = true, .crc = crc, .v1 = v1, .v2 = v2, .peak = (uint16_t)peak,
                                            .lufs = (float)loud / 100.0f, .blocks = blocks,
                                            .report = { .reread = reread, .doubtful = doubtful, .lost = lost } };
                    strcpy(track->path, line + name);
                    if (named) {
                        title_from_path(ripper->album.track[i].title, track->path);
                    }
                }
            }
            size_t used = (size_t)(end + 1 - line);
            memmove(line, line + used, held - used + 1u);
            held -= used;
            end = strchr(line, '\n');
            more = more || end;
        }
    }
    (void)files->close(file);
    if (named && ripper->status.artist[0] && ripper->status.album[0]) {
        strcpy(ripper->album.artist, ripper->status.artist);
        strcpy(ripper->album.title, ripper->status.album);
        ripper->album.source = NAMES_USER;
    }
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        all_there = all_there && (ripper->toc.track[i].data || ripper->track[i].done);
    }
    return complete && all_there;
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
    const Album *album = &ripper->album;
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
    add_tag(&tags, "ENCODEDBY=Nuno Disc Ripper");
    return tags.line;
}

static bool patch_gain(const DockFiles *files, const char *path, const char *scope, float lufs, uint16_t peak) {
    char name[32], gain[10], level[9];
    Loudness_Format(lufs, peak, gain, level);
    snprintf(name, sizeof(name), "REPLAYGAIN_%s_GAIN", scope);
    if (!FlacWriter_PatchTag(files, path, name, gain)) {
        return false;
    }
    snprintf(name, sizeof(name), "REPLAYGAIN_%s_PEAK", scope);
    return FlacWriter_PatchTag(files, path, name, level);
}

static RipResult why_card_failed(const Ripper *ripper) {
    return ripper->host->files.free_bytes(ripper->host->files.context) < SPARE_BYTES ? RIP_CARD_FULL : RIP_CARD_FAILED;
}

static RipResult why_reading_stopped(const Ripper *ripper) {
    if (ripper->reader.trouble == MMC_REFUSED) {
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

static bool track_path(const Ripper *ripper, unsigned index, char path[PATH_ROOM]) {
    char name[PATH_ROOM];
    Album_FileName(&ripper->album, &ripper->toc, index, name);
    int n = snprintf(path, PATH_ROOM, "%s/%s", ripper->folder, name);
    return n > 0 && n < (int)PATH_ROOM;
}

static RipResult rip_track(Ripper *ripper, unsigned index) {
    const DockFiles *files = &ripper->host->files;
    const TocTrack *place = &ripper->toc.track[index];
    RippedTrack *track = &ripper->track[index];
    char part[PATH_ROOM], before[PATH_ROOM];

    ripper->status.track = place->number;
    Name_Copy(ripper->status.title, sizeof(ripper->status.title), ripper->album.track[index].title, NAME_ROOM);

    snprintf(before, sizeof(before), "%s", track->path);
    memset(track, 0, sizeof(*track));
    if (!track_path(ripper, index, track->path)) {
        return RIP_CARD_FAILED;
    }
    if (snprintf(part, sizeof(part), "%s/copying.tmp", ripper->folder) >= (int)sizeof(part) ||
        !Files_MakeWayFor(files, part) ||
        !FlacWriter_Open(&ripper->writer, files, part, (uint64_t)place->sectors * SECTOR_SAMPLES, tags_for(ripper, index))) {
        return why_card_failed(ripper);
    }

    AccurateRipSum sum;
    AccurateRip_Start(&sum, place->sectors, edge_track(&ripper->toc, index, false), edge_track(&ripper->toc, index, true));
    Loudness_Start(&ripper->meter, &ripper->heard);
    Reader_Track(&ripper->reader, place->start);
    RipResult result = RIP_DONE;
    for (uint32_t at = 0; at < place->sectors && result == RIP_DONE; at += READER_WINDOW) {
        uint32_t left = place->sectors - at;
        result = copy_window(ripper, place->start + at, left < READER_WINDOW ? left : READER_WINDOW, track, &sum);
    }

    ripper->status.stage = RIP_STAGE_COPYING;
    bool saved = FlacWriter_Close(&ripper->writer);
    if (result == RIP_DONE && !ripper->reader.have_audio) {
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
        bool replace = files->exists(files->context, track->path);
        track->done = (!replace || FlacWriter_IsTrack(files, track->path, ripper->ids.musicbrainz, place->number)) &&
                      patch_gain(files, part, "TRACK", track->lufs, track->peak) &&
                      files->rename(files->context, part, track->path, replace);
        if (track->done) {
            Loudness_Merge(&ripper->album_heard, &ripper->heard);
            /* Only remove a distinct old file when installing at a vacant
             * path. On FAT a case-only edit replaces the old file in place. */
            if (!replace && before[0] && strcmp(before, track->path) != 0) {
                files->remove(files->context, before); /* an earlier copy under another name */
            }
        }
        if (!track->done || !write_log(ripper, false)) {
            result = why_card_failed(ripper);
        }
    }
    if (!track->done) {
        files->remove(files->context, part);
    }
    return result;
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
static bool folder_available(const Ripper *ripper, bool resume) {
    const DockFiles *files = &ripper->host->files;
    char path[PATH_ROOM];
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->toc.track[i].data || ripper->track[i].done) {
            continue;
        }
        if (!track_path(ripper, i, path) || (files->exists(files->context, path) &&
            !(resume && FlacWriter_IsTrack(files, path, ripper->ids.musicbrainz, ripper->toc.track[i].number)))) {
            return false;
        }
    }
    return true;
}

static bool choose_folder(Ripper *ripper, bool complete) {
    char plain[PATH_ROOM];
    Album_Folder(&ripper->album, 1u, plain);
    if (ripper->folder[0] && (!complete || strncmp(ripper->folder, plain, strlen(plain)) == 0)) {
        if (folder_available(ripper, true)) {
            return true;
        }
        /* Don't split a partially copied album across two folders. */
        for (unsigned i = 0; i < ripper->toc.count; i++) {
            if (ripper->track[i].done) {
                return false;
            }
        }
    }
    for (unsigned copy = 1; copy <= SAME_NAME_MAX; copy++) {
        Album_Folder(&ripper->album, copy, ripper->folder);
        if (folder_available(ripper, false)) {
            return true;
        }
    }
    return false;
}

static void show_album(Ripper *ripper) {
    Name_Copy(ripper->status.album, sizeof(ripper->status.album), ripper->album.title, NAME_ROOM);
    Name_Copy(ripper->status.artist, sizeof(ripper->status.artist), ripper->album.artist, NAME_ROOM);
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

    bool complete = read_log(ripper);
    if (complete && !again) {
        return RIP_ALREADY_THERE;
    }
    show_album(ripper);
    char old_folder[PATH_ROOM];
    strcpy(old_folder, ripper->folder);
    for (unsigned i = 0; complete && i < ripper->toc.count; i++) {
        ripper->track[i].done = false; /* copied afresh */
    }
    /* The disc may have been unknown the first time. */
    if (!choose_folder(ripper, complete)) {
        return RIP_CARD_FAILED;
    }

    unsigned first = 0;
    while (ripper->toc.track[first].data) {
        first++;
    }
    Mmc_Identify(host->drive, &ripper->identity);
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
    Mmc_LockTray(host->drive, true);
    Mmc_SetSpeed(host->drive, ripper->settings.speed);
    Reader_Probe(&ripper->reader, ripper->toc.track[first].start);
    if (!ripper->reader.c2) {
        ripper->reader.twice = ripper->settings.twice = true; /* nothing else would show an error */
    }

    uint32_t sectors = 0;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->track[i].done) {
            Loudness_MergeFlat(&ripper->album_heard, ripper->track[i].lufs, ripper->track[i].blocks);
            ripper->status.doubtful += ripper->track[i].report.doubtful;
        } else {
            sectors += ripper->toc.track[i].sectors;
        }
    }
    if (host->files.free_bytes(host->files.context) < (uint64_t)sectors * SECTOR_BYTES + SPARE_BYTES) {
        return RIP_CARD_FULL;
    }
    if (!write_log(ripper, false)) { /* claims the folder, before there is anything in it */
        return why_card_failed(ripper);
    }
    ripper->left_in[0] = ripper->settings.twice ? sectors : 0u;
    ripper->left_in[1] = sectors;
    ripper->work_total = (uint64_t)ripper->left_in[0] + sectors;

    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->toc.track[i].data || ripper->track[i].done) {
            continue;
        }
        RipResult result = rip_track(ripper, i);
        if (result != RIP_DONE) {
            return result;
        }
    }

    ripper->status.stage = RIP_STAGE_FINISHING;
    (void)tell(ripper);
    float lufs = Loudness_Of(&ripper->album_heard);
    uint16_t peak = 0;
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        peak = ripper->track[i].peak > peak ? ripper->track[i].peak : peak;
    }
    for (unsigned i = 0; i < ripper->toc.count; i++) {
        if (ripper->track[i].done && !patch_gain(&host->files, ripper->track[i].path, "ALBUM", lufs, peak)) {
            return why_card_failed(ripper);
        }
    }
    if (old_folder[0] && strcmp(old_folder, ripper->folder) != 0) {
        host->files.remove(host->files.context, old_folder); /* only goes if it is empty */
    }
    return write_log(ripper, true) ? RIP_DONE : why_card_failed(ripper);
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
    ripper->status.stage = result == RIP_DONE ? RIP_STAGE_DONE : result == RIP_ALREADY_THERE ? RIP_STAGE_ALREADY : RIP_STAGE_FAILED;
    ripper->status.permille = result == RIP_DONE ? 1000u : ripper->status.permille;
    ripper->status.seconds_left = 0u;
    snprintf(ripper->status.message, sizeof(ripper->status.message), "%s", RipResult_Text(result));
    (void)host->report(host->context, &ripper->status);
    return result;
}

const char *RipResult_Text(RipResult result) {
    switch (result) {
        case RIP_DONE:          return "Done";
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
