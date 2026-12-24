#ifndef DOCK_FLAC_WRITER_H
#define DOCK_FLAC_WRITER_H

#include "files.h"

#include "FLAC/stream_encoder.h"

/* Packs a track into a FLAC file. Lossless at any setting: this one is the fastest
 * that still packs well, since the dock's processor has to keep up with the drive. */

#define FLAC_WRITER_TAGS   24u
#define FLAC_WRITER_BUFFER (128u * 1024u) /* batch card writes and directory updates */

typedef struct {
    const DockFiles *files;
    DockFile *file;
    FLAC__StreamEncoder *encoder;
    FLAC__StreamMetadata *metadata[3];
    uint64_t position;         /* where the buffer starts in the file */
    uint32_t held;             /* bytes waiting in the buffer */
    uint32_t cursor;           /* the encoder's place in the buffer */
    bool failed;
    uint8_t buffer[FLAC_WRITER_BUFFER];
} FlacWriter;

/* `tags` are "NAME=value" lines, ended by NULL. */
bool FlacWriter_Open(FlacWriter *writer, const DockFiles *files, const char *path,
                     uint64_t samples, const char *const *tags);
bool FlacWriter_Add(FlacWriter *writer, const uint8_t *pcm, uint32_t samples);
/* False if anything went wrong since it was opened. Always closes the file. */
bool FlacWriter_Close(FlacWriter *writer);

/* A missing file or a different song is TRACK_OTHER. On TRACK_ERROR the
 * card could not be checked, which proves nothing. */
typedef enum { TRACK_ERROR, TRACK_OTHER, TRACK_MATCH } TrackMatch;
/* By its tags: is that song number `number` of the disc with that ID? */
TrackMatch FlacWriter_CheckTrack(const DockFiles *files, const char *path, const char *disc, unsigned number);
/* The checksum of its sound that every FLAC has in it, in hexadecimal. Other tags don't change that. */
#define AUDIO_SUM_ROOM 33u
TrackMatch FlacWriter_AudioSum(const DockFiles *files, const char *path, char sum[AUDIO_SUM_ROOM]);

/* Replaces the value of a tag in a finished file by one of the same length. */
bool FlacWriter_PatchTag(const DockFiles *files, const char *path, const char *name, const char *value);

#endif /* DOCK_FLAC_WRITER_H */
