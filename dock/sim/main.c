/* nuno-rip: the dock without a dock. It copies a make-believe disc into a folder that
 * stands in for the player's card, with the same code as the real one. */
#include "lights.h"
#include "posix_files.h"
#include "ripper.h"
#include "sim_drive.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SECTOR 2352u

typedef struct {
    SimDrive drive;
    char title[99][64];
    const char *titles[99];
    uint8_t *pcm;
    uint32_t sectors, room;
    /* Showing it. */
    const char *status_path;
    double pace;            /* times faster than a real drive; 0 = as fast as it goes */
    double slept;
    DockView view;
    bool fancy;
    uint32_t drawn;
} Rip;

/* --- The disc ---------------------------------------------------------- */

static bool grow(Rip *rip, uint32_t sectors) {
    if (rip->sectors + sectors > rip->room) {
        rip->room = (rip->sectors + sectors) * 3u / 2u;
        rip->pcm = realloc(rip->pcm, (size_t)rip->room * SECTOR);
    }
    memset(rip->pcm + (size_t)rip->sectors * SECTOR, 0, (size_t)sectors * SECTOR);
    return rip->pcm != NULL;
}

static bool add_track(Rip *rip, const char *title, const uint8_t *pcm, size_t size) {
    SimDrive *drive = &rip->drive;
    uint32_t sectors = (uint32_t)((size + SECTOR - 1u) / SECTOR);
    if (drive->tracks == 99u || sectors == 0u || !grow(rip, sectors)) {
        return false;
    }
    memcpy(rip->pcm + (size_t)rip->sectors * SECTOR, pcm, size);
    snprintf(rip->title[drive->tracks], sizeof(rip->title[0]), "%s", title);
    drive->start[drive->tracks++] = rip->sectors;
    rip->sectors += sectors;
    drive->start[drive->tracks] = rip->sectors;
    return true;
}

/* A few plucked notes, different for each track. */
static void make_demo(Rip *rip, unsigned tracks, unsigned seconds) {
    static const char *const names[] = { "Harbour Lights", "Paper Boats", "Late Train Home", "Nine Lanterns",
                                         "Salt and Copper", "The Long Way Round", "Small Hours", "Tide Table",
                                         "First Frost", "Window Seat", "Carousel", "Goodnight, Harbour" };
    static const int scale[] = { 0, 3, 5, 7, 10, 12, 15 };
    for (unsigned t = 0; t < tracks; t++) {
        size_t samples = (size_t)44100u * (seconds + 3u * (t % 4u)) + 97u * t;
        int16_t *pcm = calloc(samples, 4u);
        uint32_t luck = 12345u + t;
        size_t step = 44100u * 60u / (92u + 7u * (t % 5u)) / 2u;
        for (size_t at = 0; at + step < samples; at += step) {
            luck = luck * 1103515245u + 12345u;
            double pitch = 110.0 * pow(2.0, (scale[(luck >> 16) % 7u] + 12 * ((luck >> 24) % 3u) + (int)(t * 5u % 12u)) / 12.0);
            double side = 0.3 + 0.4 * ((luck >> 20) % 100u) / 100.0;
            for (size_t i = 0; i < 4u * step && at + i < samples; i++) {
                double x = i / 44100.0, level = 6500.0 * exp(-3.5 * x) * (i < 200u ? i / 200.0 : 1.0);
                double y = level * (sin(6.283185 * pitch * x) + 0.4 * sin(12.56637 * pitch * x) + 0.15 * sin(18.84956 * pitch * x));
                pcm[2u * (at + i)] += (int16_t)lround(y * side);
                pcm[2u * (at + i) + 1u] += (int16_t)lround(y * (1.0 - side));
            }
        }
        add_track(rip, names[t % 12u], (const uint8_t *)pcm, samples * 4u);
        free(pcm);
    }
}

static uint32_t le(const uint8_t *p, unsigned bytes) {
    uint32_t value = 0;
    while (bytes-- > 0u) value = value << 8 | p[bytes];
    return value;
}

static bool add_wav(Rip *rip, const char *path, const char *title) {
    FILE *file = fopen(path, "rb");
    uint8_t head[12], chunk[8], format[16] = {0};
    bool ok = file && fread(head, 1, 12, file) == 12 && !memcmp(head, "RIFF", 4) && !memcmp(head + 8, "WAVE", 4), added = false;
    while (ok && !added && fread(chunk, 1, 8, file) == 8) {
        uint32_t size = le(chunk + 4, 4);
        if (!memcmp(chunk, "fmt ", 4) && size >= 16u) {
            ok = fread(format, 1, 16, file) == 16 && fseeko(file, (off_t)(size - 16u + (size & 1u)), SEEK_CUR) == 0;
        } else if (!memcmp(chunk, "data", 4)) {
            ok = le(format + 2, 2) == 2u && le(format + 4, 4) == 44100u && le(format + 14, 2) == 16u;
            uint8_t *pcm = ok ? malloc(size) : NULL;
            size_t got = pcm ? fread(pcm, 1, size, file) & ~(size_t)3u : 0u;
            added = got > 0u && add_track(rip, title, pcm, got);
            free(pcm);
            ok = added;
        } else {
            ok = fseeko(file, (off_t)(size + (size & 1u)), SEEK_CUR) == 0;
        }
    }
    if (file) fclose(file);
    if (!added) fprintf(stderr, "%s is not a 16-bit, 44.1 kHz stereo WAV file.\n", path);
    return added;
}

static int only_wav(const struct dirent *entry) {
    const char *dot = strrchr(entry->d_name, '.');
    return dot && entry->d_name[0] != '.' && strcasecmp(dot, ".wav") == 0;
}

static bool load_folder(Rip *rip, const char *folder) {
    struct dirent **list = NULL;
    int count = scandir(folder, &list, only_wav, alphasort);
    if (count <= 0) {
        fprintf(stderr, "There are no WAV files in %s.\n", folder);
        return false;
    }
    bool ok = true;
    for (int i = 0; i < count; i++) {
        char path[2048], title[64];
        const char *name = list[i]->d_name;
        snprintf(path, sizeof(path), "%s/%s", folder, name);
        size_t number = strspn(name, "0123456789");
        number += number ? strspn(name + number, " .-_") : 0u;
        snprintf(title, sizeof(title), "%.*s", (int)(strlen(name) - number - 4u), name + number);
        ok = ok && add_wav(rip, path, title);
        free(list[i]);
    }
    free(list);
    return ok;
}

/* --- What happens ------------------------------------------------------ */

static uint32_t now_ms(void *context) {
    return (uint32_t)(((Rip *)context)->drive.busy_us / 1000u); /* as long as a real drive would take */
}

static void draw(Rip *rip, const RipStatus *status) {
    Light lights[LIGHTS];
    Lights_Draw(&rip->view, now_ms(rip), lights);
    printf("\r\033[K");
    for (unsigned i = 0; i < LIGHTS; i++) {
        printf("\033[38;2;%d;%d;%dm\xe2\x97\x8f\033[0m ", lights[i].red * 2 > 255 ? 255 : lights[i].red * 2,
               lights[i].green * 2 > 255 ? 255 : lights[i].green * 2, lights[i].blue * 2 > 255 ? 255 : lights[i].blue * 2);
    }
    printf(" %3u%%  %u of %u  %s", status->permille / 10u, status->track, status->tracks, status->title);
    if (status->seconds_left) printf("  (%u:%02u left)", status->seconds_left / 60u, status->seconds_left % 60u);
    if (status->stage == RIP_STAGE_REPAIRING) printf("  repairing");
    fflush(stdout);
}

static bool report(void *context, const RipStatus *status) {
    Rip *rip = context;
    rip->view.permille = status->permille;
    rip->view.mood = status->stage == RIP_STAGE_REPAIRING ? MOOD_REPAIRING : status->stage >= RIP_STAGE_FAILED || status->unread ? MOOD_FAILED
                   : status->stage >= RIP_STAGE_DONE ? MOOD_DONE : status->stage <= RIP_STAGE_IDENTIFYING ? MOOD_LOADING : MOOD_COPYING;
    if (rip->pace > 0.0) {
        double due = (double)rip->drive.busy_us / rip->pace;
        if (due > rip->slept) {
            usleep((useconds_t)(due - rip->slept));
            rip->slept = due;
        }
    }
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    uint32_t real = (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
    if (real - rip->drawn < 60u && status->stage < RIP_STAGE_DONE) {
        return true;
    }
    rip->drawn = real;
    if (rip->fancy) draw(rip, status);
    if (rip->status_path) { /* whole or not at all, for whoever is reading it */
        char fresh[2048];
        snprintf(fresh, sizeof(fresh), "%s.new", rip->status_path);
        FILE *file = fopen(fresh, "wb");
        if (file) {
            bool ok = fwrite(status, sizeof(*status), 1, file) == 1;
            if (fclose(file) == 0 && ok) (void)rename(fresh, rip->status_path);
        }
    }
    return true;
}

static int usage(void) {
    fprintf(stderr,
            "nuno-rip [options] <disc> <card>\n"
            "  <disc>             a folder of WAV files (16 bit, 44.1 kHz, stereo), or \"demo\"\n"
            "  <card>             a folder that stands in for the player's card\n"
            "  --cd-text <artist> <album>   names on the disc itself; the tracks get the files' names\n"
            "  --scratch <second> <length>  a scratch, that many sectors (1/75 s) long\n"
            "  --hole <second> <length>     a place that cannot be read at all\n"
            "  --pace <times>     so many times faster than a real drive (default: at once)\n"
            "  --status <file>    also write what the player is told; see nuno-sim --dock\n"
            "  --tracks <n>, --seconds <n>  how much music the demo has\n"
            "  --again            copy the disc even if it is there\n");
    return 2;
}

int main(int argc, char **argv) {
    static Rip rip;
    static Ripper ripper;
    static PosixCard card;
    const char *artist = NULL, *album = NULL, *place[2] = { NULL, NULL };
    unsigned places = 0, tracks = 8, seconds = 24;
    bool again = false;

    SimDrive_Init(&rip.drive);
    for (int i = 1; i < argc; i++) {
        int left = argc - 1 - i;
        bool scratch = strcmp(argv[i], "--scratch") == 0, hole = strcmp(argv[i], "--hole") == 0;
        if (strcmp(argv[i], "--cd-text") == 0 && left >= 2) {
            artist = argv[++i], album = argv[++i];
        } else if ((scratch || hole) && left >= 2 && rip.drive.scratches < 8u) {
            rip.drive.scratch[rip.drive.scratches++] = (Scratch){ .first = (uint32_t)(atof(argv[i + 1]) * 75.0),
                .count = (uint32_t)atoi(argv[i + 2]), .wrong = 0.5, .unreadable = hole };
            i += 2;
        } else if (strcmp(argv[i], "--pace") == 0 && left >= 1) {
            rip.pace = atof(argv[++i]);
        } else if (strcmp(argv[i], "--status") == 0 && left >= 1) {
            rip.status_path = argv[++i];
        } else if (strcmp(argv[i], "--tracks") == 0 && left >= 1) {
            tracks = (unsigned)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--seconds") == 0 && left >= 1) {
            seconds = (unsigned)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--again") == 0) {
            again = true;
        } else if (argv[i][0] != '-' && places < 2u) {
            place[places++] = argv[i];
        } else {
            return usage();
        }
    }
    if (places != 2u || tracks == 0u || tracks > 99u || seconds < 4u || seconds > 600u) {
        return usage();
    }

    struct stat info;
    if (stat(place[0], &info) == 0 && S_ISDIR(info.st_mode)) {
        if (!load_folder(&rip, place[0])) return 1;
    } else if (strcmp(place[0], "demo") == 0) {
        make_demo(&rip, tracks, seconds);
    } else {
        fprintf(stderr, "There is no folder %s.\n", place[0]);
        return 1;
    }
    rip.drive.pcm = rip.pcm;
    static uint8_t text[32768];
    if (album) {
        for (unsigned i = 0; i < rip.drive.tracks; i++) rip.titles[i] = rip.title[i];
        rip.drive.cd_text_size = SimDrive_MakeCdText(text, sizeof(text), album, artist, rip.titles, NULL, rip.drive.tracks);
        rip.drive.cd_text = text;
    }
    if (stat(place[1], &info) != 0 || !S_ISDIR(info.st_mode)) {
        fprintf(stderr, "There is no folder %s.\n", place[1]);
        return 1;
    }
    snprintf(card.root, sizeof(card.root), "%s", place[1]);

    RipSettings settings;
    RipHost host = { .drive = &rip.drive.mmc, .files = PosixFiles(&card), .context = &rip, .now_ms = now_ms, .report = report };
    RipSettings_Load(&settings, &host.files);
    uint32_t *seen = malloc(READER_WINDOW * sizeof(*seen));
    rip.fancy = isatty(STDOUT_FILENO);
    RipResult result = seen ? Ripper_Run(&ripper, &host, &settings, seen, again) : RIP_STOPPED;

    printf("%s%s: %s - %s\n", rip.fancy ? "\r\033[K" : "", result == RIP_PARTLY || result == RIP_OLD_KEPT ? ripper.status.message : RipResult_Text(result), ripper.album.artist, ripper.album.title);
    if (result == RIP_DONE || result == RIP_PARTLY) {
        printf("%s%s\n", card.root, ripper.copy.folder);
        for (unsigned i = 0; i < ripper.toc.count; i++) {
            const RippedTrack *track = &ripper.copy.track[i];
            if (!track->done) {
                printf("%2u  %s  (not copied)\n", ripper.toc.track[i].number, ripper.album.track[i].title);
                continue;
            }
            printf("%2u  %08x  %6.1f LUFS  %s%s\n", ripper.toc.track[i].number, (unsigned)track->crc, (double)track->lufs,
                   ripper.album.track[i].title, track->report.doubtful ? "  (damaged)" : track->report.reread ? "  (repaired)" : "");
        }
        printf("A real drive would have taken about %u min.\n", (unsigned)(rip.drive.busy_us / 60000000u) + 1u);
    }
    free(seen);
    free(rip.pcm);
    return result == RIP_DONE || result == RIP_ALREADY_THERE ? 0 : 1;
}
