#ifndef NUNO_TRACK_TAGS_H
#define NUNO_TRACK_TAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define TRACK_TEXT_SIZE 64 /* including the terminator */

/* What a music file says about itself. Text is UTF-8, reduced to the characters
 * the font can draw; anything the file does not say is left empty or zero. */
typedef struct {
    char title[TRACK_TEXT_SIZE];
    char artist[TRACK_TEXT_SIZE];
    char album[TRACK_TEXT_SIZE];
    char album_artist[TRACK_TEXT_SIZE];
    char genre[TRACK_TEXT_SIZE];
    char composer[TRACK_TEXT_SIZE];
    uint16_t track;
    uint16_t disc;
    bool compilation;
    uint32_t seconds;
    /* What to change the volume by to make tracks equally loud: ReplayGain, or
     * else iTunes Sound Check. The peak is relative to full scale, 0 if unknown;
     * a gain above 1 / peak would clip. */
    bool has_gain;
    float gain_db;
    float peak;
} TrackTags;

/* Reads the tags of MP3, FLAC, WAV, AIFF and M4A files. False if the file cannot
 * be opened or holds no audio that we can play. */
bool TrackTags_Read(const char *path, TrackTags *tags);

/* A picture inside a music file, in bytes from the start of the file. If it is
 * unsynchronised, every zero that follows a 0xFF was added and is to be left out;
 * the size includes them. */
typedef struct {
    uint32_t offset;
    uint32_t size;
    bool unsynchronised;
} TrackArtwork;

/* Where the front cover is inside a music file; false if there is none. */
bool TrackTags_FindArtwork(const char *path, TrackArtwork *art);

/* Where the audio starts, past any ID3v2 tags (which can hold megabytes of
 * cover art). */
long TrackTags_AudioOffset(FILE *file);

/* Copy UTF-8 text in the reduced form used by TrackTags. */
void TrackText_FromUtf8(char *out, size_t size, const char *utf8);

#endif /* NUNO_TRACK_TAGS_H */
