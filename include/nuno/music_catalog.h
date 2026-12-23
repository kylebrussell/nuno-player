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
    float gain_db;        /* to bring it to the usual loudness; 0 if not known */
} MusicLibraryTrack;

typedef enum {
    /* Lists of songs, which can be played: */
    MUSIC_LIST_TRACKS,          /* in album order */
    MUSIC_LIST_SONGS,           /* by title */
    MUSIC_LIST_GENRE_SONGS,     /* one genre's, or one artist's in that genre */
    MUSIC_LIST_COMPOSER_SONGS,
    MUSIC_LIST_PLAYLIST_SONGS,
    MUSIC_LIST_ON_THE_GO,       /* songs picked on the player itself */
    /* Lists of further lists: */
    MUSIC_LIST_ARTISTS,
    MUSIC_LIST_ALBUMS,          /* all albums by name */
    MUSIC_LIST_ARTIST_ALBUMS,   /* one artist's; starts with "All Songs" if several */
    MUSIC_LIST_COVERS,          /* all albums by artist */
    MUSIC_LIST_GENRES,
    MUSIC_LIST_GENRE_ARTISTS,   /* starts with "All Songs" if several */
    MUSIC_LIST_COMPOSERS,
    MUSIC_LIST_PLAYLISTS,       /* ends with "On-The-Go" */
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

/* Rebuild the catalog from the music files and playlists below `root`. */
bool MusicCatalog_Scan(const char *root, MusicScanProgress progress, void *context);
void MusicCatalog_Clear(void);
/* Different for every change to the files on the card. */
uint32_t MusicCatalog_Key(void);

size_t MusicCatalog_TrackCount(void);
bool MusicCatalog_IsFull(void); /* some files were left out */
bool MusicCatalog_GetTrack(size_t track, MusicLibraryTrack *out);

/* A song by something that stays the same when others are added to the card. */
uint32_t MusicCatalog_SongId(size_t track);
bool MusicCatalog_FindSong(uint32_t id, size_t *track);
/* The number of its album, in the order of MUSIC_LIST_COVERS. */
size_t MusicCatalog_Album(size_t track);

/* Everything of one kind: not for the kinds that belong to one genre, artist,
 * composer or playlist. */
MusicList MusicCatalog_List(MusicListKind kind);
const char *MusicList_Text(const MusicList *list, size_t row);
/* The capital letter that a row is filed under, '#' for anything else, or 0 if
 * the list is not in alphabetical order. */
char MusicList_Letter(const MusicList *list, size_t row);
/* What is behind a row of a list of lists. */
MusicList MusicList_Open(const MusicList *list, size_t row);
/* True for lists whose rows are songs rather than further lists. */
bool MusicList_IsPlayable(const MusicList *list);
/* The catalog's number for a song in a playable list. For a list of albums, that
 * of the album's first song. */
size_t MusicList_Track(const MusicList *list, size_t row);

/* The On-The-Go playlist. False if it is full. */
#define ON_THE_GO_MAX 500u
bool MusicCatalog_AddOnTheGo(size_t track);
void MusicCatalog_ClearOnTheGo(void);

/* Room behind the catalog for the order in which songs are to be played. */
#define CATALOG_QUEUE_EXTRA 1024u /* more than there are tracks: playlists repeat */
uint16_t *MusicCatalog_QueueSpace(size_t *capacity);

#endif /* NUNO_MUSIC_CATALOG_H */
