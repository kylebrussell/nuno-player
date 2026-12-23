#ifndef NUNO_MUSIC_CATALOG_H
#define NUNO_MUSIC_CATALOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Index of the music on the card, held in one fixed block of memory.
 *
 * Tracks are kept in artist, album, track-number order, so an artist or an
 * album is simply a run of consecutive tracks. Lists of names or titles are
 * extra orderings of the same tracks.
 */

/* About 10,000 typical tracks per megabyte. */
#ifndef NUNO_CATALOG_BYTES
#define NUNO_CATALOG_BYTES (1024u * 1024u)
#endif

typedef struct {
    const char *title;
    const char *album;
    const char *artist;
    const char *folder;   /* below the library root; may be empty */
    const char *filename;
    uint32_t duration_seconds;
} MusicLibraryTrack;

typedef enum {
    MUSIC_LIST_TRACKS,         /* songs in album order */
    MUSIC_LIST_SONGS,          /* songs by title */
    MUSIC_LIST_ARTISTS,
    MUSIC_LIST_ALBUMS,         /* all albums by name */
    MUSIC_LIST_ARTIST_ALBUMS,  /* one artist's; starts with "All Songs" if several */
} MusicListKind;

/* A menu's worth of music, small enough to copy around. */
typedef struct {
    MusicListKind kind;
    uint16_t first;
    uint16_t count;
} MusicList;

/* Called during a scan. `total` is 0 while files are still being found. Return
 * false to give up; the catalog is then empty. */
typedef bool (*MusicScanProgress)(void *context, size_t done, size_t total);

/* Rebuild the catalog from the MP3 and FLAC files below `root`. */
bool MusicCatalog_Scan(const char *root, MusicScanProgress progress, void *context);
void MusicCatalog_Clear(void);

size_t MusicCatalog_TrackCount(void);
bool MusicCatalog_IsFull(void); /* some files were left out */
bool MusicCatalog_GetTrack(size_t track, MusicLibraryTrack *out);

/* The whole library as one of TRACKS, SONGS, ARTISTS or ALBUMS. */
MusicList MusicCatalog_List(MusicListKind kind);
const char *MusicList_Text(const MusicList *list, size_t row);
/* What is behind a row of ARTISTS, ALBUMS or ARTIST_ALBUMS. */
MusicList MusicList_Open(const MusicList *list, size_t row);
/* True for lists whose rows are songs rather than further lists. */
bool MusicList_IsPlayable(const MusicList *list);
/* The catalog's number for a song in a playable list. */
size_t MusicList_Track(const MusicList *list, size_t row);

#endif /* NUNO_MUSIC_CATALOG_H */
