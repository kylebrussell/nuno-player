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
 * card could not be checked, so keep its place in the log for a retry. */
typedef enum { TRACK_ERROR, TRACK_OTHER, TRACK_MATCH } TrackMatch;
TrackMatch FlacWriter_CheckTrack(const DockFiles *files, const char *path, const char *disc, unsigned number);
/* The ID of the disc that a FLAC says it came from, or "". False if the card could not be read. */
bool FlacWriter_DiscOf(const DockFiles *files, const char *path, char *disc, size_t room);
bool FlacWriter_IsTrack(const DockFiles *files, const char *path, const char *disc, unsigned number);
/* A tag moved by another program can span two card sectors. If so, first
 * counts the bytes in the first sector and each part gets its own CRC. */
typedef struct { unsigned first; uint32_t head, tail; } FlacTagSplit;

/* Checks the file size, STREAMINFO and Vorbis comments without reading the audio.
 * Check the two album tags separately because finishing changes them one at a time. */
typedef struct {
    uint32_t fixed, gain, peak;
    FlacTagSplit gain_split, peak_split;
} FlacMetadataCrc;
/* FAILED: the card could not be read. STRANGE: it could, but another program has left more or
 * less there than the format allows, so there are no checksums. The song may still play. */
typedef enum { METADATA_FAILED, METADATA_STRANGE, METADATA_KNOWN } MetadataResult;
MetadataResult FlacWriter_MetadataCrc(const DockFiles *files, const char *path, FlacMetadataCrc *crc);

/* Copy an earlier FLAC into a temporary file. The first two fields of
 * names are the album gain and peak, followed by the new album's names.
 * The encoder must be closed. Reuses its buffer for the transfer. */
bool FlacWriter_CopyNamed(FlacWriter *writer, const DockFiles *files, const char *from, const char *to,
                          const char *const *names);

/* Replaces the value of a tag in a finished file by one of the same length. Absent also
 * if the length differs, as it can after another program was there. */
typedef enum { TAG_CHANGED, TAG_ABSENT, TAG_FAILED } TagResult;
TagResult FlacWriter_PatchTag(const DockFiles *files, const char *path, const char *name, const char *value);

#endif /* DOCK_FLAC_WRITER_H */
