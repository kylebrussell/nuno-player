#include "nuno/music_library.h"

#include "nuno/filesystem.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(PATH_MAX)
#define PATH_MAX 512
#endif

#define NO_TRACK ((size_t)-1)

typedef struct {
    char root[PATH_MAX];
    MusicList source;
    uint16_t *order;       /* catalog numbers of the songs, as they are to be played */
    size_t count;
    size_t current_index;
    size_t current_song;   /* its catalog number */
    MusicLibraryTrack current;
    ShuffleMode shuffle;
    RepeatMode repeat;
    bool initialised;
} MusicLibraryState;

static MusicLibraryState g_library = { .current_index = NO_TRACK };
static uint32_t s_random = 0x9E3779B9u;

/* --- Order ------------------------------------------------------------ */

void MusicLibrary_StirRandom(uint32_t value) {
    s_random = (s_random ^ value) * 2654435761u + 1u;
}

uint32_t MusicLibrary_Random(uint32_t below) {
    /* xorshift32, which must not start from 0 */
    s_random = s_random ? s_random : 1u;
    s_random ^= s_random << 13;
    s_random ^= s_random >> 17;
    s_random ^= s_random << 5;
    return (uint32_t)(((uint64_t)s_random * below) >> 32);
}

/* For sorting whole albums into a random order. */
static uint32_t s_album_seed;
static size_t s_first_album;

static uint32_t album_rank(uint16_t song) {
    size_t album = MusicCatalog_Album(song);
    if (album == s_first_album) {
        return 0u;
    }
    uint32_t mixed = ((uint32_t)album ^ s_album_seed) * 2654435761u;
    mixed ^= mixed >> 15;
    return (mixed * 2246822519u) | 1u;
}

static int compare_albums(const void *left, const void *right) {
    uint16_t a = *(const uint16_t *)left, b = *(const uint16_t *)right;
    uint32_t x = album_rank(a), y = album_rank(b);
    return (x != y) ? (x < y ? -1 : 1) : (int)a - (int)b;
}

/* Fill the queue from its source. Returns where `song`, at `row` of the source,
 * has ended up. */
static size_t arrange(size_t row, size_t song) {
    size_t capacity;
    uint16_t *order = MusicCatalog_QueueSpace(&capacity);
    size_t count = (g_library.source.count < capacity) ? g_library.source.count : capacity;
    g_library.order = order;
    g_library.count = count;
    for (size_t i = 0U; i < count; ++i) {
        order[i] = (uint16_t)MusicList_Track(&g_library.source, i);
    }
    if (row >= count) {
        return row;
    }

    if (g_library.shuffle == SHUFFLE_SONGS) {
        order[row] = order[0];
        order[0] = (uint16_t)song;
        for (size_t i = count - 1U; i > 1U; --i) {
            size_t other = 1U + MusicLibrary_Random((uint32_t)i);
            uint16_t moved = order[i];
            order[i] = order[other];
            order[other] = moved;
        }
        return 0U;
    }
    if (g_library.shuffle == SHUFFLE_ALBUMS) {
        s_album_seed = MusicLibrary_Random(UINT32_MAX);
        s_first_album = MusicCatalog_Album(song);
        qsort(order, count, sizeof(order[0]), compare_albums);
        for (row = 0U; order[row] != song; ++row) {
        }
    }
    return row;
}

size_t MusicLibrary_SetQueue(const MusicList *queue, size_t row) {
    if (!queue || !MusicList_IsPlayable(queue) || row >= queue->count) {
        return NO_TRACK;
    }
    g_library.source = *queue;
    g_library.current_index = NO_TRACK;
    return arrange(row, MusicList_Track(queue, row));
}

MusicList MusicLibrary_GetQueueSource(void) {
    return g_library.source;
}

void MusicLibrary_SetShuffle(ShuffleMode mode) {
    if (mode == g_library.shuffle) {
        return;
    }
    g_library.shuffle = mode;
    if (g_library.current_index == NO_TRACK) {
        return;
    }
    /* The song's row in the source, which may have changed if it is the
     * On-The-Go list. */
    size_t row = 0U;
    while (row < g_library.source.count &&
           MusicList_Track(&g_library.source, row) != g_library.current_song) {
        row++;
    }
    if (row < g_library.source.count) {
        g_library.current_index = arrange(row, g_library.current_song);
    }
}

ShuffleMode MusicLibrary_GetShuffle(void) {
    return g_library.shuffle;
}

void MusicLibrary_SetRepeat(RepeatMode mode) {
    g_library.repeat = mode;
}

RepeatMode MusicLibrary_GetRepeat(void) {
    return g_library.repeat;
}

/* --- Library ---------------------------------------------------------- */

static void queue_everything(void) {
    g_library.current_index = NO_TRACK;
    g_library.source = MusicCatalog_List(MUSIC_LIST_TRACKS);
    (void)arrange(NO_TRACK, NO_TRACK);
}

bool MusicLibrary_Init(const char *library_root) {
    const char *root = library_root ? library_root : NUNO_DEFAULT_LIBRARY_PATH;
    size_t length = strlen(root);

    if (length == 0U || length >= sizeof(g_library.root)) {
        return false;
    }

    memset(&g_library, 0, sizeof(g_library));
    memcpy(g_library.root, root, length + 1U);
    g_library.initialised = true;
    queue_everything();
    return true;
}

bool MusicLibrary_Rescan(MusicScanProgress progress, void *context) {
    if (!g_library.initialised) {
        return false;
    }
    MusicLibrary_Clear();
    bool found = MusicCatalog_Scan(g_library.root, progress, context);
    queue_everything();
    return found;
}

void MusicLibrary_Clear(void) {
    MusicCatalog_Clear();
    queue_everything();
}

const char *MusicLibrary_GetRoot(void) {
    return g_library.initialised ? g_library.root : NULL;
}

size_t MusicLibrary_GetTrackCount(void) {
    return g_library.count;
}

const MusicLibraryTrack *MusicLibrary_GetCurrentTrack(void) {
    return (g_library.current_index == NO_TRACK) ? NULL : &g_library.current;
}

size_t MusicLibrary_GetCurrentSong(void) {
    return (g_library.current_index == NO_TRACK) ? NO_TRACK : g_library.current_song;
}

size_t MusicLibrary_GetCurrentIndex(void) {
    return g_library.current_index;
}

static bool track_path(const MusicLibraryTrack *track, char *path, size_t size) {
    int written = snprintf(path, size, "%s/%s%s%s", g_library.root, track->folder,
                           track->folder[0] ? "/" : "", track->filename);
    return written > 0 && (size_t)written < size;
}

bool MusicLibrary_GetSongPath(size_t song, char *path, size_t size) {
    MusicLibraryTrack track;
    return MusicCatalog_GetTrack(song, &track) && track_path(&track, path, size);
}

bool MusicLibrary_GetCurrentPath(char *path, size_t size) {
    return path && g_library.current_index != NO_TRACK && track_path(&g_library.current, path, size);
}

/* --- Moving through the queue ----------------------------------------- */

bool MusicLibrary_OpenTrack(size_t index) {
    MusicLibraryTrack track;
    char path[PATH_MAX];
    if (!g_library.initialised || index >= g_library.count ||
        !MusicCatalog_GetTrack(g_library.order[index], &track) ||
        !track_path(&track, path, sizeof(path))) {
        return false;
    }
    if (!FileSystem_OpenFile(path)) {
        printf("Cannot open %s\n", path);
        return false;
    }
    g_library.current = track;
    g_library.current_song = g_library.order[index];
    g_library.current_index = index;
    return true;
}

bool MusicLibrary_OpenNextTrack(void) {
    size_t index = g_library.current_index;
    for (size_t tries = 0U; tries < g_library.count; ++tries) {
        index++; /* NO_TRACK + 1 is 0, so this also starts at the beginning. */
        if (index >= g_library.count) {
            if (g_library.repeat == REPEAT_OFF) {
                return false;
            }
            index = 0U;
        }
        if (MusicLibrary_OpenTrack(index)) {
            return true;
        }
    }
    return false;
}

bool MusicLibrary_OpenPreviousTrack(void) {
    size_t index = g_library.current_index;
    if (index == NO_TRACK) {
        return false;
    }
    for (size_t tries = 0U; tries < g_library.count; ++tries) {
        if (index == 0U) {
            if (g_library.repeat == REPEAT_OFF) {
                return false;
            }
            index = g_library.count;
        }
        index--;
        if (MusicLibrary_OpenTrack(index)) {
            return true;
        }
    }
    return false;
}

bool MusicLibrary_OpenFollowingTrack(void) {
    if (g_library.repeat == REPEAT_ONE && g_library.current_index != NO_TRACK &&
        MusicLibrary_OpenTrack(g_library.current_index)) {
        return true;
    }
    return MusicLibrary_OpenNextTrack();
}

bool MusicLibrary_HasPreviousTrack(void) {
    return g_library.current_index != NO_TRACK &&
           (g_library.current_index > 0U || g_library.repeat != REPEAT_OFF);
}

bool MusicLibrary_HasNextTrack(void) {
    return g_library.count > 0U &&
           (g_library.current_index + 1U < g_library.count || g_library.repeat != REPEAT_OFF);
}

size_t MusicLibrary_GetRemainingTracks(void) {
    if (g_library.repeat != REPEAT_OFF) {
        return g_library.count;
    }
    size_t next = g_library.current_index + 1U;
    return (next < g_library.count) ? g_library.count - next : 0U;
}
