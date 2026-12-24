#ifndef DOCK_SECURE_READER_H
#define DOCK_SECURE_READER_H

#include "checksum.h"
#include "mmc.h"

/*
 * Reads a track until it is sure of it.
 *
 * First the whole track (or half an hour of it) is read once just to remember a
 * checksum of every sector. Then it is read again, to be kept. The two readings are minutes apart, so the
 * second one comes from the disc and not from the drive's memory. Sectors that
 * agree, without the drive reporting an error, are good. Any other is read again,
 * slower if need be, until enough readings agree.
 */

#define READER_CHUNK      23u    /* sectors handed over at a time */
#define READER_RAW_CHUNK  (READER_CHUNK + 1u) /* one more covers the drive's offset; under 64 KB */
#define READER_CANDIDATES 4u
#define READER_WINDOW     (30u * 60u * SECTORS_PER_SECOND) /* sectors checked at a time: half an hour */
#define READER_SPOTS      16u

typedef struct {
    uint32_t reread;       /* sectors that needed another look */
    uint32_t doubtful;     /* kept without enough agreement */
    uint32_t lost;         /* never read at all, so silent; also counted as doubtful */
    struct { uint32_t first, count; } spot[READER_SPOTS]; /* where the doubtful ones are, from the track's start */
    uint32_t spots;
} ReaderReport;

typedef struct {
    MmcDrive *drive;
    int32_t offset;        /* samples the drive reads too early; from offsets.h */
    bool c2;               /* the drive can point out bytes it was not sure of */
    bool twice;            /* read every track twice, not only the damaged spots */
    uint8_t agree;         /* readings that must match once there has been trouble */
    uint8_t attempts;      /* extra readings before giving up */
    uint32_t disc_end;     /* nothing is read from here on */

    /* Called now and then; false stops everything. */
    bool (*going_on)(void *context, bool repairing);
    void *context;

    uint32_t *seen;        /* READER_WINDOW checksums from the first reading */
    uint32_t track_start;  /* what the report counts from */
    ReaderReport report;
    bool have_audio;       /* got at least one sector of this track from the drive */
    MmcResult trouble;     /* MMC_GONE or a refusal that is not localized damage */

    uint8_t raw[READER_RAW_CHUNK * SECTOR_WITH_C2];
    uint8_t fresh[READER_CHUNK * SECTOR_BYTES];
    struct {
        uint32_t checksum[READER_CANDIDATES];
        uint8_t votes[READER_CANDIDATES];
        bool have[READER_CANDIDATES];
        uint8_t pcm[READER_CANDIDATES][SECTOR_BYTES];
    } vote[READER_CHUNK];
} SecureReader;

/* Finds out whether the drive reports unsure bytes, by trying it on a real sector. */
void Reader_Probe(SecureReader *reader, uint32_t sector);

/* A new track: starts its report. */
void Reader_Track(SecureReader *reader, uint32_t start);
/* The first reading of a window. */
bool Reader_Survey(SecureReader *reader, uint32_t start, uint32_t sectors);
/* Starts the second one; then ask for the same window in chunks, in order. */
bool Reader_Begin(SecureReader *reader, uint32_t start);
bool Reader_Next(SecureReader *reader, uint32_t start, uint32_t at, uint32_t count, uint8_t *out);

#endif /* DOCK_SECURE_READER_H */
