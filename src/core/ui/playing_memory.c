#include "playing_memory.h"

#include "nuno/audio_buffer.h"
#include "nuno/audio_pipeline.h"
#include "nuno/music_catalog.h"
#include "nuno/music_library.h"
#include "nuno/storage.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/* Raise this when the layout or the meaning changes. */
#define MEMORY_VERSION 1u

typedef struct {
    uint32_t version;
    uint32_t catalog;  /* the list and row are for this one only */
    uint32_t song;
    uint32_t seconds;
    MusicList list;
    uint16_t row;
    uint16_t loaded;   /* there was a song */
    uint16_t picked_count;
    uint32_t picked[ON_THE_GO_MAX];
} Memory;

_Static_assert(sizeof(Memory) <= STORAGE_MAX_BYTES, "must fit its place");

static Memory s_memory; /* too large for a stack */

/* Where a song is in a list. */
static size_t find_row(const MusicList *list, size_t song) {
    size_t row = 0u;
    while (row < list->count && MusicList_Track(list, row) != song) {
        row++;
    }
    return row;
}

void PlayingMemory_Save(void) {
    if (MusicCatalog_TrackCount() == 0u) {
        return;
    }
    memset(&s_memory, 0, sizeof(s_memory));
    s_memory.version = MEMORY_VERSION;
    s_memory.catalog = MusicCatalog_Key();

    MusicList picked = MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
    s_memory.picked_count = picked.count;
    for (size_t i = 0u; i < picked.count; ++i) {
        s_memory.picked[i] = MusicCatalog_SongId(MusicList_Track(&picked, i));
    }

    if (MusicLibrary_GetCurrentTrack()) {
        size_t song = MusicLibrary_GetCurrentSong();
        s_memory.loaded = 1u;
        s_memory.song = MusicCatalog_SongId(song);
        s_memory.seconds = AudioBuffer_GetTrackSeconds();
        s_memory.list = MusicLibrary_GetQueueSource();
        /* The same song can be in a playlist more than once. */
        s_memory.row = (uint16_t)(MusicLibrary_GetShuffle() == SHUFFLE_OFF ? MusicLibrary_GetCurrentIndex()
                                                                           : find_row(&s_memory.list, song));
    }
    (void)Storage_Save(STORAGE_PLAYING, &s_memory, sizeof(s_memory));
}

void PlayingMemory_Restore(void) {
    if (!Storage_Load(STORAGE_PLAYING, &s_memory, sizeof(s_memory)) ||
        s_memory.version != MEMORY_VERSION || s_memory.picked_count > ON_THE_GO_MAX) {
        return;
    }
    size_t song;
    for (size_t i = 0u; i < s_memory.picked_count; ++i) {
        if (MusicCatalog_FindSong(s_memory.picked[i], &song)) {
            (void)MusicCatalog_AddOnTheGo(song);
        }
    }
    if (s_memory.loaded != 1u || !MusicCatalog_FindSong(s_memory.song, &song)) {
        return;
    }
    MusicList list = s_memory.list;
    if (list.kind == MUSIC_LIST_ON_THE_GO) {
        /* The active queue can outlive a cleared or edited playlist. Use
         * the rows just restored, before looking up a possibly missing row. */
        list = MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
    }
    size_t row = s_memory.row;
    if (s_memory.catalog != MusicCatalog_Key() || row >= list.count || MusicList_Track(&list, row) != song) {
        /* The source has changed, so go on through the whole library. */
        list = MusicCatalog_List(MUSIC_LIST_TRACKS);
        row = find_row(&list, song);
    }
    (void)AudioPipeline_CueList(&list, row, s_memory.seconds);
}
