#ifndef NUNO_TRACK_TAGS_H
#define NUNO_TRACK_TAGS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define TRACK_TEXT_SIZE 64 /* including the terminator */

/* What a music file says about itself. Text is reduced to the characters the
 * font can draw; anything the file does not say is left empty or zero. */
typedef struct {
    char title[TRACK_TEXT_SIZE];
    char artist[TRACK_TEXT_SIZE];
    char album[TRACK_TEXT_SIZE];
    char album_artist[TRACK_TEXT_SIZE];
    uint16_t track;
    uint16_t disc;
    bool compilation;
    uint32_t seconds;
} TrackTags;

/* Reads ID3v2.2-2.4, ID3v1 and FLAC comments. False if the file cannot be
 * opened or holds neither MP3 nor FLAC audio. */
bool TrackTags_Read(const char *path, TrackTags *tags);

/* Where the audio starts, past any ID3v2 tags (which can hold megabytes of
 * cover art). */
long TrackTags_AudioOffset(FILE *file);

/* Copy UTF-8 text in the reduced form used by TrackTags. */
void TrackText_FromUtf8(char *out, size_t size, const char *utf8);

#endif /* NUNO_TRACK_TAGS_H */
