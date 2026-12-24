#ifndef DOCK_RIPPER_H
#define DOCK_RIPPER_H

#include "album.h"
#include "files.h"
#include "flac_writer.h"
#include "loudness.h"
#include "secure_reader.h"

#include "nuno/rip_status.h"

/* Copies one disc to the player's card, from the contents list to the last tag. */

#define SETTINGS_PATH  "/.nuno/dock.ini"
#define LOG_FOLDER     "/.nuno/rips"

typedef struct {
    bool twice;            /* check = twice | once */
    bool eject;            /* eject = yes | no, when a disc is finished */
    bool offset_known;     /* offset = <samples>, for a drive that is not in our list */
    int32_t offset;
    unsigned speed;        /* speed = <times playing speed>, 0 = the drive's best */
} RipSettings;

typedef enum {
    RIP_DONE,
    RIP_PARTLY,            /* some songs cannot be read; the others are there */
    RIP_ALREADY_THERE,     /* whoever put it there, and none of it was changed */
    RIP_NO_AUDIO,
    RIP_UNREADABLE,        /* the contents list or every song */
    RIP_CARD_FULL,
    RIP_CARD_FAILED,
    RIP_DRIVE_GONE,
    RIP_STOPPED,
} RipResult;

typedef struct {
    MmcDrive *drive;
    DockFiles files;
    void *context;
    uint32_t (*now_ms)(void *context);
    /* Often called; false stops the copy. What is finished stays, and the same disc
     * carries on from there another time. */
    bool (*report)(void *context, const RipStatus *status);
    ReaderSilences *silences;  /* kept from one try to the next; NULL = there is no next */
} RipHost;

typedef struct {
    bool done;             /* the file at `path` is the one to keep */
    bool earlier;          /* it is from an earlier copy; if not done, only until there is a new one */
    bool unread;           /* nothing of it could be read this time */
    bool has_metadata_crc;
    FlacMetadataCrc metadata_crc; /* recognizes an unfinished install even when FAT recycles a cluster */
    uint64_t file_id;      /* fallback for tags that can't be checksummed, zero for older logs */
    uint32_t crc, v1, v2;
    uint16_t peak;
    float lufs;
    uint32_t blocks;       /* heard, 0.1 s each */
    ReaderReport report;
    char path[PATH_ROOM];
} RippedTrack;

typedef struct {
    const RipHost *host;
    RipSettings settings;
    Toc toc;
    DiscIds ids;
    Album album;
    DriveIdentity identity;
    RippedTrack track[TOC_MAX_TRACKS];
    char folder[PATH_ROOM];
    char album_gain[10], album_peak[9]; /* exact values to finish writing after a cut */
    bool forced;           /* a fresh copy was requested, until the whole attempt ends */
    bool replacing;        /* a forced copy has yet to replace its first song */
    struct {               /* an old file that a song has just been moved or copied away from */
        unsigned number;   /* the song's */
        RippedTrack original; /* empty path = there is none */
    } leaving;
    struct {               /* what the log said before */
        Album album;
        bool finished;     /* with every song there or known to be unreadable */
        bool twice, c2;
        char folder[PATH_ROOM];
        char into[PATH_ROOM]; /* where a forced copy was going when it was cut short */
        unsigned pending;     /* only this song could have been installed ahead of the log */
        char destination[PATH_ROOM];
        bool ahead;           /* and it was */
        Album target;         /* the names that a forced copy was giving */
    } before;

    RipStatus status;
    uint64_t work_done, work_total;   /* sectors, over both readings */
    uint32_t phase_ms[2], phase_sectors[2];
    uint32_t left_in[2];              /* sectors still to go in each */
    uint32_t phase_started;
    unsigned phase;

    SecureReader reader;
    FlacWriter writer;
    LoudnessHistogram heard, album_heard;
    Loudness meter;
    uint8_t pcm[READER_CHUNK * SECTOR_BYTES];
    uint8_t text[8192];
} Ripper;

void RipSettings_Default(RipSettings *settings);
void RipSettings_Load(RipSettings *settings, const DockFiles *files);

/* `seen` holds READER_WINDOW numbers. `again` copies a disc that is there already. */
RipResult Ripper_Run(Ripper *ripper, const RipHost *host, const RipSettings *settings, uint32_t *seen, bool again);

/* A few words for the player's screen. */
const char *RipResult_Text(RipResult result);

#endif /* DOCK_RIPPER_H */
