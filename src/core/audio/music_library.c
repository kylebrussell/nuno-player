#include "nuno/music_library.h"

#include "nuno/filesystem.h"

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#if !defined(PATH_MAX)
#define PATH_MAX 512
#endif

#define NO_TRACK ((size_t)-1)

typedef struct {
    char root[PATH_MAX];
    MusicList queue;
    size_t current_index;
    MusicLibraryTrack current;
    bool initialised;
} MusicLibraryState;

static MusicLibraryState g_library = { .current_index = NO_TRACK };

bool MusicLibrary_Init(const char *library_root) {
    const char *root = library_root ? library_root : NUNO_DEFAULT_LIBRARY_PATH;
    size_t length = strlen(root);

    if (length == 0U || length >= sizeof(g_library.root)) {
        return false;
    }

    memset(&g_library, 0, sizeof(g_library));
    memcpy(g_library.root, root, length + 1U);
    g_library.current_index = NO_TRACK;
    g_library.queue = MusicCatalog_List(MUSIC_LIST_TRACKS);
    g_library.initialised = true;
    return true;
}

bool MusicLibrary_Rescan(MusicScanProgress progress, void *context) {
    if (!g_library.initialised) {
        return false;
    }
    MusicLibrary_Clear();
    bool found = MusicCatalog_Scan(g_library.root, progress, context);
    g_library.queue = MusicCatalog_List(MUSIC_LIST_TRACKS);
    return found;
}

void MusicLibrary_Clear(void) {
    g_library.current_index = NO_TRACK;
    MusicCatalog_Clear();
    g_library.queue = MusicCatalog_List(MUSIC_LIST_TRACKS);
}

void MusicLibrary_SetQueue(const MusicList *queue) {
    if (queue && MusicList_IsPlayable(queue)) {
        g_library.queue = *queue;
        g_library.current_index = NO_TRACK;
    }
}

const char *MusicLibrary_GetRoot(void) {
    return g_library.initialised ? g_library.root : NULL;
}

size_t MusicLibrary_GetTrackCount(void) {
    return g_library.queue.count;
}

const MusicLibraryTrack *MusicLibrary_GetCurrentTrack(void) {
    return (g_library.current_index == NO_TRACK) ? NULL : &g_library.current;
}

size_t MusicLibrary_GetCurrentIndex(void) {
    return g_library.current_index;
}

static bool track_path(const MusicLibraryTrack *track, char *path, size_t size) {
    int written = snprintf(path, size, "%s/%s%s%s", g_library.root, track->folder,
                           track->folder[0] ? "/" : "", track->filename);
    return written > 0 && (size_t)written < size;
}

bool MusicLibrary_GetCurrentPath(char *path, size_t size) {
    return path && g_library.current_index != NO_TRACK && track_path(&g_library.current, path, size);
}

bool MusicLibrary_OpenTrack(size_t index) {
    MusicLibraryTrack track;
    char path[PATH_MAX];
    if (!g_library.initialised || index >= g_library.queue.count ||
        !MusicCatalog_GetTrack(MusicList_Track(&g_library.queue, index), &track) ||
        !track_path(&track, path, sizeof(path))) {
        return false;
    }
    if (!FileSystem_OpenFile(path)) {
        printf("Cannot open %s\n", path);
        return false;
    }
    g_library.current = track;
    g_library.current_index = index;
    return true;
}

bool MusicLibrary_OpenNextTrack(void) {
    /* NO_TRACK + 1 is 0, so this also starts at the beginning. */
    for (size_t i = g_library.current_index + 1U; i < g_library.queue.count; ++i) {
        if (MusicLibrary_OpenTrack(i)) {
            return true;
        }
    }
    return false;
}

bool MusicLibrary_OpenPreviousTrack(void) {
    if (g_library.current_index == NO_TRACK) {
        return false;
    }
    for (size_t i = g_library.current_index; i-- > 0U;) {
        if (MusicLibrary_OpenTrack(i)) {
            return true;
        }
    }
    return false;
}

bool MusicLibrary_HasPreviousTrack(void) {
    return g_library.current_index != NO_TRACK && g_library.current_index > 0U;
}

bool MusicLibrary_HasNextTrack(void) {
    return g_library.current_index + 1U < g_library.queue.count;
}

size_t MusicLibrary_GetRemainingTracks(void) {
    size_t next = g_library.current_index + 1U;
    return (next < g_library.queue.count) ? g_library.queue.count - next : 0U;
}
