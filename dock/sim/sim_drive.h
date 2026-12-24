#ifndef DOCK_SIM_DRIVE_H
#define DOCK_SIM_DRIVE_H

#include "mmc.h"

/* A CD drive made of software. It speaks the same commands as a real one, reads its
 * disc from memory, and can be given scratches and bad habits. */

typedef struct {
    uint32_t first, count; /* sectors */
    double wrong;          /* chance that one reading of a sector comes out wrong */
    bool unreadable;       /* it only ever reports an error here */
    bool stuck;            /* it is always wrong in the same way */
    uint32_t slow_ms;      /* and each sector takes this long. No answer at all if a command takes too long */
} Scratch;

typedef struct {
    MmcDrive mmc;          /* give this to the ripper */

    /* The disc. */
    unsigned tracks;
    uint32_t start[100];   /* and the end of the disc after the last track */
    bool data[100];
    bool pre_emphasis;
    const uint8_t *pcm;    /* start[tracks] sectors */
    const uint8_t *cd_text;
    uint32_t cd_text_size;

    /* The drive. */
    char model[17];
    int32_t offset;        /* reads this many samples too early */
    bool has_c2;
    bool refuse_audio;     /* can read the table of contents but not READ CD */
    double c2_misses;      /* chance that a wrong reading is not flagged */
    uint32_t memory;       /* sectors it remembers; 0 = none */
    Scratch scratch[8];
    unsigned scratches;
    bool empty, open, locked, gone;
    bool vague;            /* an open tray is just "no disc" to it, unless asked about events */
    bool no_events;        /* and it cannot be asked */
    uint32_t gone_after;   /* sectors until it stops answering; 0 = never */
    uint8_t silent_on;     /* it stops answering when it gets this command */
    unsigned waking;       /* asked so many times, it has yet to find the disc */

    /* What happened. */
    uint32_t sectors_read;
    unsigned timeouts;     /* commands that took too long */
    unsigned speed;
    uint32_t position, epoch;
    uint64_t busy_us;      /* the time a real drive would have taken, roughly */
    uint8_t sense[3];
} SimDrive;

/* Sets up everything but the disc's contents. */
void SimDrive_Init(SimDrive *drive);

/* Builds CD-Text from the names of an album and its tracks. */
uint32_t SimDrive_MakeCdText(uint8_t *out, uint32_t room, const char *title, const char *artist,
                             const char *const *track_titles, const char *const *track_artists, unsigned tracks);

#endif /* DOCK_SIM_DRIVE_H */
