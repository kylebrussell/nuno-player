#ifndef NUNO_MUSIC_LIBRARY_H
#define NUNO_MUSIC_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nuno/music_catalog.h"

#ifndef NUNO_DEFAULT_LIBRARY_PATH
#define NUNO_DEFAULT_LIBRARY_PATH "assets/music"
#endif

/*
 * What is playing and what comes next. The songs come from the catalog; the
 * queue is whichever list the user started playing from, in the order in which
 * it is to be played. Track numbers here are positions in that queue.
 */

typedef enum {
    SHUFFLE_OFF,
    SHUFFLE_SONGS,
    SHUFFLE_ALBUMS, /* whole albums, each in its own order */
} ShuffleMode;

typedef enum {
    REPEAT_OFF,
    REPEAT_ONE,
    REPEAT_ALL,
} RepeatMode;

bool MusicLibrary_Init(const char *library_root);
/* Search the library folder again. Afterwards nothing is current and the queue
 * is every song. Stop playback first: the old catalog is gone at once. */
bool MusicLibrary_Rescan(MusicScanProgress progress, void *context);
/* Forget everything, for example because the card was taken out. */
void MusicLibrary_Clear(void);

/* Make a list the queue, to be started from one of its rows. Returns where that
 * row has ended up: at the front, if songs are shuffled. */
size_t MusicLibrary_SetQueue(const MusicList *queue, size_t row);
/* The list that the queue was made from. */
MusicList MusicLibrary_GetQueueSource(void);

/* These take effect at once, without disturbing the current track. */
void MusicLibrary_SetShuffle(ShuffleMode mode);
ShuffleMode MusicLibrary_GetShuffle(void);
void MusicLibrary_SetRepeat(RepeatMode mode);
RepeatMode MusicLibrary_GetRepeat(void);
/* Anything unpredictable, such as when a button was pressed. */
void MusicLibrary_StirRandom(uint32_t value);
uint32_t MusicLibrary_Random(uint32_t below);

const char *MusicLibrary_GetRoot(void);
size_t MusicLibrary_GetTrackCount(void);
/* NULL if nothing is current. Its contents change with the track. */
const MusicLibraryTrack *MusicLibrary_GetCurrentTrack(void);
/* Its number in the catalog. */
size_t MusicLibrary_GetCurrentSong(void);
bool MusicLibrary_GetCurrentPath(char *path, size_t size);
/* The file of any song in the catalog. */
bool MusicLibrary_GetSongPath(size_t song, char *path, size_t size);
size_t MusicLibrary_GetCurrentIndex(void);
bool MusicLibrary_OpenTrack(size_t index);
/* The nearest track in that direction whose file can be opened, going round when
 * repeating. */
bool MusicLibrary_OpenNextTrack(void);
bool MusicLibrary_HasNextTrack(void);
bool MusicLibrary_OpenPreviousTrack(void);
bool MusicLibrary_HasPreviousTrack(void);
/* What follows when the track ends by itself: the same one if repeating it. */
bool MusicLibrary_OpenFollowingTrack(void);
size_t MusicLibrary_GetRemainingTracks(void);

#endif /* NUNO_MUSIC_LIBRARY_H */
