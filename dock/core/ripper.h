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
#define LOG_FOLDER     "/.nuno/rips"     /* a log for each finished disc */
#define COPY_FOLDER    "/.nuno/copying"  /* a folder for each unfinished one */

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
    RIP_OLD_KEPT,          /* the same for a fresh copy: the album stays as it was until they can be */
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
    /* Often called; false stops the copy. The songs that are finished wait out of sight, and
     * the same disc carries on from there another time. */
    bool (*report)(void *context, const RipStatus *status);
    ReaderSilences *silences;  /* kept from one try to the next; NULL = there is no next */
} RipHost;

typedef struct {
    bool done;             /* its file is whole: at `path`, or without one in the hidden album */
    bool kept;             /* it was in the album already, and this copy adds others to it */
    bool unread;           /* nothing of it could be read */
    bool here, theirs;     /* what a look at the card says: our file is there, or somebody else's */
    char sum[AUDIO_SUM_ROOM]; /* of its sound, as the FLAC itself has it */
    uint32_t crc, v1, v2;
    uint16_t peak;
    float lufs;
    uint32_t blocks;       /* heard, 0.1 s each */
    ReaderReport report;
    char path[PATH_ROOM];
} RippedTrack;

/* What a file on the card says about a disc: the log of a finished one, or how far
 * the copy of another has got. Their lines are the same. */
typedef struct {
    bool complete;         /* a log with every song in it, or a copy that got as far as its first song */
    bool damaged;
    uint32_t crc;          /* of the text */
    char id[DISC_ID_LENGTH + 1u];
    Toc toc;
    Album album;
    char drive[48], offset[24], check[16];
    char folder[PATH_ROOM]; /* where the album is, or is about to go */
    char gain[10], peak[9]; /* the album's, as in the tags */
    RippedTrack track[TOC_MAX_TRACKS];
    /* Only for a copy. */
    bool fresh;            /* of a disc that is there already, because somebody insisted */
    bool adding;           /* only the songs that `folder` lacks */
    bool ready;            /* to go to /Music, and from then on it only goes forwards */
    uint32_t replaces;     /* the log there was at that time, 0 = none */
} DiscRecord;

typedef struct {
    const RipHost *host;
    RipSettings settings;
    Toc toc;
    DiscIds ids;
    Album album;           /* the names to use */
    DriveIdentity identity;
    DiscRecord log;        /* from when this disc was last finished */
    DiscRecord copy;       /* one that isn't finished, */
    char place[PATH_ROOM]; /* and its folder in COPY_FOLDER */
    bool noted;            /* the card knows that a fresh copy was asked for, so don't ask again */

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
