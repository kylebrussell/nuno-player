#include "artwork.h"

#include "nuno/image.h"
#include "nuno/music_library.h"
#include "nuno/platform.h"
#include "nuno/track_tags.h"

#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PATH_SIZE    512u
#define SLOTS        9 /* seven covers on the screen, and two more */
#define SLOT_PIXELS  (ARTWORK_SIZE * ARTWORK_SIZE)
#define LARGE_PIXELS (ARTWORK_LARGE_SIZE * ARTWORK_LARGE_SIZE)
#define LARGE_SLOTS  4 /* the first ones make room for a large cover */

_Static_assert(LARGE_SLOTS * SLOT_PIXELS >= LARGE_PIXELS, "a large cover must fit in its slots");

typedef struct {
    enum { SLOT_EMPTY, SLOT_LOADING, SLOT_READY, SLOT_NONE } state;
    bool large;     /* in slot 0, reaching over the next ones */
    size_t album;
    uint32_t used;  /* the last frame that wanted it */
} Slot;

static uint16_t s_pixels[SLOTS * SLOT_PIXELS];
static uint8_t s_work[IMAGE_WORK_BYTES] __attribute__((aligned(8)));
static Slot s_slots[SLOTS];
static uint32_t s_frame = 1u;
static bool s_news;
static void (*s_wake)(void);

/* The most wanted cover that is missing in this frame. */
static struct {
    bool wanted;
    bool large;
    size_t album;
    size_t song;
} s_next;

/* One job at a time goes to the worker. Everything here belongs to it while the
 * state is JOB_GIVEN, and to the drawing side otherwise. */
static struct {
    atomic_int state;
    atomic_bool cancel;
    char path[PATH_SIZE];
    uint16_t *out;
    int size;
    int slot;
    enum { FOUND, NOT_FOUND, STOPPED } result;
} s_job;

enum { JOB_NONE, JOB_GIVEN, JOB_DONE };

/* --- Drawing side ----------------------------------------------------- */

static void collect(void) {
    if (atomic_load_explicit(&s_job.state, memory_order_acquire) != JOB_DONE) {
        return;
    }
    Slot *slot = &s_slots[s_job.slot];
    slot->state = (s_job.result == FOUND) ? SLOT_READY : (s_job.result == NOT_FOUND) ? SLOT_NONE : SLOT_EMPTY;
    s_news = true;
    atomic_store(&s_job.state, JOB_NONE);
}

static Artwork get(size_t song, bool large) {
    size_t album = MusicCatalog_Album(song);
    collect();
    for (int i = 0; i < SLOTS; ++i) {
        Slot *slot = &s_slots[i];
        if (slot->state == SLOT_EMPTY || slot->album != album || slot->large != large) {
            continue;
        }
        slot->used = s_frame;
        return (Artwork){
            .state = (slot->state == SLOT_READY) ? ARTWORK_READY
                   : (slot->state == SLOT_NONE)  ? ARTWORK_NONE : ARTWORK_LOADING,
            .image = { &s_pixels[i * SLOT_PIXELS], large ? ARTWORK_LARGE_SIZE : ARTWORK_SIZE },
        };
    }
    if (!s_next.wanted) {
        s_next.wanted = true;
        s_next.large = large;
        s_next.album = album;
        s_next.song = song;
    }
    return (Artwork){ .state = ARTWORK_LOADING };
}

Artwork Artwork_Get(size_t song) {
    return get(song, false);
}

Artwork Artwork_GetLarge(size_t song) {
    return get(song, true);
}

/* Whether a large cover covers this slot too. */
static bool under_large(int i) {
    return i > 0 && i < LARGE_SLOTS && s_slots[0].large && s_slots[0].state != SLOT_EMPTY;
}

/* The slot that has not been wanted for the longest time, or -1 if all were
 * wanted in this frame. */
static int find_slot(void) {
    int oldest = -1;
    for (int i = 0; i < SLOTS; ++i) {
        const Slot *slot = under_large(i) ? &s_slots[0] : &s_slots[i];
        if (slot->state == SLOT_EMPTY && slot == &s_slots[i]) {
            return i;
        }
        if (slot->used != s_frame && (oldest < 0 || slot->used < s_slots[oldest].used)) {
            oldest = under_large(i) ? 0 : i;
        }
    }
    return oldest;
}

static void give_job(void) {
    int i = s_next.large ? 0 : find_slot();
    if (i < 0 || !MusicLibrary_GetSongPath(s_next.song, s_job.path, sizeof(s_job.path))) {
        return;
    }
    for (int j = 1; s_next.large && j < LARGE_SLOTS; ++j) {
        s_slots[j].state = SLOT_EMPTY;
    }
    s_slots[i] = (Slot){ .state = SLOT_LOADING, .large = s_next.large, .album = s_next.album, .used = s_frame };
    s_job.slot = i;
    s_job.out = &s_pixels[i * SLOT_PIXELS];
    s_job.size = s_next.large ? ARTWORK_LARGE_SIZE : ARTWORK_SIZE;
    atomic_store(&s_job.cancel, false);
    atomic_store_explicit(&s_job.state, JOB_GIVEN, memory_order_release);
    if (s_wake) {
        s_wake();
    }
}

void Artwork_EndFrame(void) {
    collect();
    if (s_next.wanted) {
        if (atomic_load(&s_job.state) == JOB_NONE) {
            give_job();
        } else if (s_slots[s_job.slot].used != s_frame) {
            atomic_store(&s_job.cancel, true); /* the user has moved on */
        }
    }
    s_next.wanted = false;
    s_frame++;
}

bool Artwork_TakeNews(void) {
    collect();
    bool news = s_news;
    s_news = false;
    return news;
}

bool Artwork_IsBusy(void) {
    return atomic_load(&s_job.state) == JOB_GIVEN;
}

void Artwork_Stop(void) {
    atomic_store(&s_job.cancel, true);
    while (Artwork_IsBusy()) {
        platform_delay_ms(1u);
    }
    collect();
    memset(s_slots, 0, sizeof(s_slots));
    s_next.wanted = false;
    s_news = false;
}

void Artwork_SetWake(void (*wake)(void)) {
    s_wake = wake;
}

/* --- Worker ----------------------------------------------------------- */

typedef struct {
    FILE *file;
    uint32_t left;
    bool unsynchronised; /* a zero was put after every FF, to be left out */
    bool after_ff;
} Picture;

static size_t read_picture(void *context, void *out, size_t bytes) {
    Picture *picture = context;
    uint8_t *data = out;
    size_t got = 0u;
    while (got < bytes && picture->left > 0u) {
        size_t wanted = bytes - got;
        size_t count = fread(data + got, 1u, wanted < picture->left ? wanted : picture->left, picture->file);
        if (count == 0u) {
            break;
        }
        picture->left -= (uint32_t)count;
        if (!picture->unsynchronised) {
            got += count;
            continue;
        }
        size_t kept = got;
        for (size_t i = got; i < got + count; ++i) {
            bool leave_out = picture->after_ff && data[i] == 0u;
            picture->after_ff = !leave_out && data[i] == 0xFFu;
            if (!leave_out) {
                data[kept++] = data[i];
            }
        }
        got = kept;
    }
    return got;
}

static bool keep_going(void *context) {
    (void)context;
    return !atomic_load_explicit(&s_job.cancel, memory_order_relaxed);
}

static bool decode(Picture *picture) {
    ImageSource source = {
        .read = read_picture,
        .keep_going = keep_going,
        .context = picture,
        .work = s_work,
        .work_bytes = sizeof(s_work),
    };
    bool ok = picture->file && Image_DecodeSquare(&source, s_job.out, s_job.size) == IMAGE_OK;
    if (picture->file) {
        fclose(picture->file);
    }
    return ok;
}

static bool from_song(void) {
    TrackArtwork found;
    if (!TrackTags_FindArtwork(s_job.path, &found)) {
        return false;
    }
    Picture picture = { fopen(s_job.path, "rb"), found.size, found.unsynchronised, false };
    if (picture.file && fseek(picture.file, (long)found.offset, SEEK_SET) != 0) {
        fclose(picture.file);
        return false;
    }
    return decode(&picture);
}

static bool from_folder(void) {
    static const char *const names[] = { "cover.jpg", "folder.jpg", "front.jpg", "album.jpg",
                                         "cover.png", "folder.png" };
    char path[PATH_SIZE];
    const char *slash = strrchr(s_job.path, '/');
    int folder = slash ? (int)(slash - s_job.path) + 1 : 0;
    for (size_t i = 0u; i < sizeof(names) / sizeof(names[0]) && keep_going(NULL); ++i) {
        if (snprintf(path, sizeof(path), "%.*s%s", folder, s_job.path, names[i]) >= (int)sizeof(path)) {
            continue;
        }
        Picture picture = { fopen(path, "rb"), UINT32_MAX, false, false };
        if (picture.file && decode(&picture)) {
            return true;
        }
    }
    return false;
}

bool Artwork_Work(void) {
    if (atomic_load_explicit(&s_job.state, memory_order_acquire) != JOB_GIVEN) {
        return false;
    }
    bool found = keep_going(NULL) && (from_song() || from_folder());
    s_job.result = found ? FOUND : keep_going(NULL) ? NOT_FOUND : STOPPED;
    atomic_store_explicit(&s_job.state, JOB_DONE, memory_order_release);
    return true;
}
