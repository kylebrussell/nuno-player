#ifndef NUNO_MUSIC_LIBRARY_H
#define NUNO_MUSIC_LIBRARY_H

#include <stdbool.h>
#include <stddef.h>

#include "nuno/music_catalog.h"

#ifndef NUNO_DEFAULT_LIBRARY_PATH
#define NUNO_DEFAULT_LIBRARY_PATH "assets/music"
#endif

/*
 * What is playing and what comes next. The songs come from the catalog; the
 * queue is whichever list the user started playing from, and track numbers here
 * are positions in that queue.
 */

bool MusicLibrary_Init(const char *library_root);
/* Search the library folder again. Afterwards nothing is current and the queue
 * is every song. Stop playback first: the old catalog is gone at once. */
bool MusicLibrary_Rescan(MusicScanProgress progress, void *context);
/* Forget everything, for example because the card was taken out. */
void MusicLibrary_Clear(void);
void MusicLibrary_SetQueue(const MusicList *queue);

const char *MusicLibrary_GetRoot(void);
size_t MusicLibrary_GetTrackCount(void);
/* NULL if nothing is current. Its contents change with the track. */
const MusicLibraryTrack *MusicLibrary_GetCurrentTrack(void);
bool MusicLibrary_GetCurrentPath(char *path, size_t size);
size_t MusicLibrary_GetCurrentIndex(void);
bool MusicLibrary_OpenTrack(size_t index);
/* The nearest track in that direction whose file can be opened. */
bool MusicLibrary_OpenNextTrack(void);
bool MusicLibrary_HasNextTrack(void);
bool MusicLibrary_OpenPreviousTrack(void);
bool MusicLibrary_HasPreviousTrack(void);
size_t MusicLibrary_GetRemainingTracks(void);

#endif /* NUNO_MUSIC_LIBRARY_H */
