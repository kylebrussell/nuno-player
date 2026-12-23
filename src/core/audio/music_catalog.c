#include "nuno/music_catalog.h"

#include "nuno/filesystem.h"
#include "nuno/library_cache.h"
#include "nuno/track_tags.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/*
 * The block holds, from the bottom up: the header, the tracks, then four lists
 * of track or album numbers. Text is stored from the top down. A piece of text
 * is known by its distance from the end of the text, so when the scan is done
 * the text can be moved down to close the gap and the whole thing saved in one
 * piece.
 */

#define CATALOG_VERSION 2u
#define PATH_SIZE       512u
#define MAX_DEPTH       8u
#define MAX_TRACKS      65000u
/* Room kept for each file's title, and its share of the other names. */
#define TEXT_PER_TRACK  40u
#define NAME_SLOTS      8192u

typedef uint32_t TextRef;

typedef struct {
    TextRef folder;
    TextRef file;
    TextRef title;
    TextRef artist;
    TextRef album;
    TextRef group; /* whose album it is; the artist unless the file says otherwise */
    uint16_t number; /* disc and track */
    uint16_t seconds;
} Track;

typedef struct {
    uint32_t used; /* bytes to save, including this header */
    uint32_t text_end;
    uint16_t tracks;
    uint16_t artists;
    uint16_t albums;
    uint16_t full;
} Header;

static union {
    Header header;
    uint8_t bytes[NUNO_CATALOG_BYTES];
    uint32_t align;
} s_store;

/* Only used while scanning. */
static struct {
    size_t text_size;
    uint32_t key;
    char path[PATH_SIZE];
    size_t root_length;
    unsigned depth;
    TextRef folder;
    MusicScanProgress progress;
    void *context;
    bool stopped;
    TextRef names[NAME_SLOTS]; /* artists, albums and folders already stored */
} s_scan;

static Track *tracks(void) {
    return (Track *)(void *)(s_store.bytes + sizeof(Header));
}

/* The four orderings, in this sequence after the tracks. */
static uint16_t *songs_by_title(void) { return (uint16_t *)(void *)(tracks() + s_store.header.tracks); }
static uint16_t *artist_starts(void) { return songs_by_title() + s_store.header.tracks; }
static uint16_t *album_starts(void) { return artist_starts() + s_store.header.artists; }
static uint16_t *albums_by_name(void) { return album_starts() + s_store.header.albums; }

/* 0 stands for text there was no room for. */
static const char *text(TextRef ref) {
    return ref ? (const char *)s_store.bytes + s_store.header.text_end - ref : "";
}

/* --- Building --------------------------------------------------------- */

static size_t space_left(void) {
    return s_store.header.text_end - s_scan.text_size - sizeof(Header) -
           s_store.header.tracks * (sizeof(Track) + 4u * sizeof(uint16_t));
}

static TextRef add_text(const char *string) {
    size_t size = strlen(string) + 1u;
    if (size > space_left()) {
        s_store.header.full = 1u;
        return 0u;
    }
    s_scan.text_size += size;
    memcpy(s_store.bytes + s_store.header.text_end - s_scan.text_size, string, size);
    return (TextRef)s_scan.text_size;
}

static uint32_t hash(uint32_t value, const void *data, size_t size) {
    const uint8_t *bytes = data;
    for (size_t i = 0u; i < size; ++i) {
        value = (value ^ bytes[i]) * 16777619u;
    }
    return value;
}

/* Store a name that many tracks share only once. */
static TextRef add_name(const char *name) {
    size_t slot = hash(2166136261u, name, strlen(name)) % NAME_SLOTS;
    for (size_t tries = 0u; tries < NAME_SLOTS; ++tries) {
        TextRef ref = s_scan.names[slot];
        if (ref == 0u) {
            return s_scan.names[slot] = add_text(name);
        }
        if (strcmp(text(ref), name) == 0) {
            return ref;
        }
        slot = (slot + 1u) % NAME_SLOTS;
    }
    return add_text(name);
}

static bool is_music(const char *name) {
    const char *dot = strrchr(name, '.');
    return dot && (strcasecmp(dot, ".mp3") == 0 || strcasecmp(dot, ".flac") == 0);
}

static bool visit(void *context, const FileSystemEntry *entry);

static void scan_folder(void) {
    TextRef parent = s_scan.folder;
    const char *relative = s_scan.path + s_scan.root_length;
    s_scan.folder = add_name(relative[0] == '/' ? relative + 1 : relative);
    if (s_scan.folder == 0u) {
        s_scan.stopped = true; /* its files could not be found again */
    } else {
        (void)FileSystem_ListFolder(s_scan.path, visit, NULL);
    }
    s_scan.folder = parent;
}

static bool visit(void *context, const FileSystemEntry *entry) {
    (void)context;
    size_t length = strlen(s_scan.path);
    if (length + 1u + strlen(entry->name) >= sizeof(s_scan.path)) {
        return true;
    }

    if (entry->is_folder) {
        if (s_scan.depth < MAX_DEPTH) {
            s_scan.path[length] = '/';
            strcpy(s_scan.path + length + 1u, entry->name);
            s_scan.depth++;
            scan_folder();
            s_scan.depth--;
            s_scan.path[length] = '\0';
        }
        return !s_scan.stopped;
    }
    if (!is_music(entry->name)) {
        return true;
    }

    size_t needed = sizeof(Track) + 4u * sizeof(uint16_t) + strlen(entry->name) + 1u + TEXT_PER_TRACK;
    if (s_store.header.tracks >= MAX_TRACKS ||
        space_left() < needed + s_store.header.tracks * TEXT_PER_TRACK) {
        s_store.header.full = 1u;
        s_scan.stopped = true;
        return false;
    }
    Track *track = &tracks()[s_store.header.tracks];
    memset(track, 0, sizeof(*track));
    s_store.header.tracks++;
    track->folder = s_scan.folder;
    track->file = add_text(entry->name);

    /* Include both terminators so moving part of a filename into the folder
     * changes the cache key even when the size and timestamp stay the same. */
    const char *folder = text(track->folder);
    s_scan.key = hash(s_scan.key, folder, strlen(folder) + 1u);
    s_scan.key = hash(s_scan.key, entry->name, strlen(entry->name) + 1u);
    s_scan.key = hash(s_scan.key, &entry->size, sizeof(entry->size));
    s_scan.key = hash(s_scan.key, &entry->modified, sizeof(entry->modified));

    if (s_scan.progress && !s_scan.progress(s_scan.context, s_store.header.tracks, 0u)) {
        s_store.header.tracks = 0u;
        s_scan.stopped = true;
        return false;
    }
    return true;
}

static void read_track(Track *track) {
    static TrackTags tags; /* too big for a comfortable place on the stack */
    const char *file = text(track->file);
    const char *folder = text(track->folder);

    int length = snprintf(s_scan.path + s_scan.root_length, sizeof(s_scan.path) - s_scan.root_length,
                          "/%s%s%s", folder, folder[0] ? "/" : "", file);
    if (length < 0 || (size_t)length >= sizeof(s_scan.path) - s_scan.root_length ||
        !TrackTags_Read(s_scan.path, &tags)) {
        memset(&tags, 0, sizeof(tags));
    }

    if (tags.title[0] == '\0') {
        TrackText_FromUtf8(tags.title, sizeof(tags.title), file);
        char *dot = strrchr(tags.title, '.');
        if (dot && dot != tags.title) {
            *dot = '\0';
        }
    }
    if (tags.album[0] == '\0' && folder[0]) {
        const char *slash = strrchr(folder, '/');
        TrackText_FromUtf8(tags.album, sizeof(tags.album), slash ? slash + 1 : folder);
    }
    if (tags.artist[0] == '\0') {
        strcpy(tags.artist, tags.album_artist[0] ? tags.album_artist : "Unknown Artist");
    }
    if (tags.album[0] == '\0') {
        strcpy(tags.album, "Unknown Album");
    }
    const char *group = tags.album_artist[0] ? tags.album_artist
                      : tags.compilation     ? "Various Artists"
                                             : tags.artist;

    track->title = add_text(tags.title);
    if (track->title == 0u) {
        track->title = track->file;
    }
    track->artist = add_name(tags.artist);
    track->album = add_name(tags.album);
    track->group = add_name(group);
    track->number = (uint16_t)((tags.disc % 64u) * 1000u + (tags.track < 1000u ? tags.track : 999u));
    track->seconds = (uint16_t)(tags.seconds < 65535u ? tags.seconds : 65535u);
}

/* --- Order ------------------------------------------------------------ */

/* File "The Beatles" under B, but keep "Band" and "The Band" distinct. */
static const char *sort_key(const char *name) {
    return strncasecmp(name, "the ", 4u) == 0 ? name + 4 : name;
}

static int compare_names(TextRef a, TextRef b) {
    if (a == b) {
        return 0;
    }
    const char *x = text(a), *y = text(b);
    int order = strcasecmp(sort_key(x), sort_key(y));
    return order ? order : strcasecmp(x, y);
}

static int compare_tracks(const void *left, const void *right) {
    const Track *a = left, *b = right;
    int order = compare_names(a->group, b->group);
    if (order == 0) order = compare_names(a->album, b->album);
    if (order == 0) order = (int)a->number - (int)b->number;
    if (order == 0) order = compare_names(a->title, b->title);
    if (order == 0) order = strcmp(text(a->file), text(b->file));
    return order;
}

static int compare_titles(const void *left, const void *right) {
    uint16_t a = *(const uint16_t *)left, b = *(const uint16_t *)right;
    int order = compare_names(tracks()[a].title, tracks()[b].title);
    return order ? order : (int)a - (int)b;
}

static int compare_albums(const void *left, const void *right) {
    uint16_t a = *(const uint16_t *)left, b = *(const uint16_t *)right;
    int order = compare_names(tracks()[album_starts()[a]].album, tracks()[album_starts()[b]].album);
    return order ? order : (int)a - (int)b;
}

static bool starts_artist(size_t i) {
    return i == 0u || compare_names(tracks()[i].group, tracks()[i - 1u].group) != 0;
}

static bool starts_album(size_t i) {
    return starts_artist(i) || compare_names(tracks()[i].album, tracks()[i - 1u].album) != 0;
}

static void build_lists(void) {
    Header *header = &s_store.header;
    const uint16_t count = header->tracks;
    qsort(tracks(), count, sizeof(Track), compare_tracks);

    header->artists = 0u;
    header->albums = 0u;
    for (uint16_t i = 0u; i < count; ++i) {
        header->artists += starts_artist(i);
        header->albums += starts_album(i);
    }
    uint16_t artist = 0u, album = 0u;
    for (uint16_t i = 0u; i < count; ++i) {
        songs_by_title()[i] = i;
        if (starts_artist(i)) {
            artist_starts()[artist++] = i;
        }
        if (starts_album(i)) {
            album_starts()[album] = i;
            albums_by_name()[album] = album;
            album++;
        }
    }
    qsort(songs_by_title(), count, sizeof(uint16_t), compare_titles);
    qsort(albums_by_name(), header->albums, sizeof(uint16_t), compare_albums);

    /* Close the gap between the lists and the text. */
    uint8_t *lists_end = (uint8_t *)(albums_by_name() + header->albums);
    memmove(lists_end, s_store.bytes + header->text_end - s_scan.text_size, s_scan.text_size);
    header->text_end = (uint32_t)(lists_end - s_store.bytes) + (uint32_t)s_scan.text_size;
    header->used = header->text_end;
}

void MusicCatalog_Clear(void) {
    memset(&s_store.header, 0, sizeof(s_store.header));
}

bool MusicCatalog_Scan(const char *root, MusicScanProgress progress, void *context) {
    MusicCatalog_Clear();
    memset(&s_scan, 0, sizeof(s_scan));
    s_scan.root_length = strlen(root);
    if (s_scan.root_length >= sizeof(s_scan.path)) {
        return false;
    }
    strcpy(s_scan.path, root);
    s_scan.progress = progress;
    s_scan.context = context;
    s_scan.key = 2166136261u + CATALOG_VERSION * NUNO_CATALOG_BYTES;
    s_store.header.text_end = sizeof(s_store.bytes);

    scan_folder();
    size_t count = s_store.header.tracks;
    if (count == 0u) {
        MusicCatalog_Clear();
        return false;
    }

    /* The lists above are kept in memory only, so loading replaces them. */
    Header found = s_store.header;
    if (LibraryCache_Load(s_scan.key, &s_store, sizeof(s_store))) {
        if (s_store.header.tracks == count && s_store.header.used <= sizeof(s_store.bytes)) {
            return true;
        }
        MusicCatalog_Clear();
        return false;
    }
    s_store.header = found;

    for (size_t i = 0u; i < count; ++i) {
        read_track(&tracks()[i]);
        if (progress && !progress(context, i + 1u, count)) {
            MusicCatalog_Clear();
            return false;
        }
    }
    build_lists();
    LibraryCache_Save(s_scan.key, &s_store, s_store.header.used);
    return true;
}

/* --- Reading ---------------------------------------------------------- */

size_t MusicCatalog_TrackCount(void) {
    return s_store.header.tracks;
}

bool MusicCatalog_IsFull(void) {
    return s_store.header.full != 0u;
}

bool MusicCatalog_GetTrack(size_t index, MusicLibraryTrack *out) {
    if (index >= s_store.header.tracks) {
        return false;
    }
    const Track *track = &tracks()[index];
    *out = (MusicLibraryTrack){
        .title = text(track->title),
        .album = text(track->album),
        .artist = text(track->artist),
        .folder = text(track->folder),
        .filename = text(track->file),
        .duration_seconds = track->seconds,
    };
    return true;
}

MusicList MusicCatalog_List(MusicListKind kind) {
    const Header *header = &s_store.header;
    uint16_t count = (kind == MUSIC_LIST_ARTISTS) ? header->artists
                   : (kind == MUSIC_LIST_ALBUMS)  ? header->albums
                                                  : header->tracks;
    return (MusicList){ .kind = kind, .first = 0u, .count = count };
}

static MusicList album_tracks(uint16_t album) {
    uint16_t first = album_starts()[album];
    uint16_t end = (album + 1u < s_store.header.albums) ? album_starts()[album + 1u]
                                                        : s_store.header.tracks;
    return (MusicList){ .kind = MUSIC_LIST_TRACKS, .first = first, .count = (uint16_t)(end - first) };
}

/* One artist's albums: `first` is the first album, `count` counts rows, of which
 * the top one is "All Songs" when there is more than one album. */
static MusicList artist_albums(uint16_t artist) {
    const Header *header = &s_store.header;
    uint16_t start = artist_starts()[artist];
    uint16_t end = (artist + 1u < header->artists) ? artist_starts()[artist + 1u] : header->tracks;
    uint16_t low = 0u, high = header->albums;
    while (low < high) {
        uint16_t middle = (uint16_t)((low + high) / 2u);
        if (album_starts()[middle] < start) {
            low = (uint16_t)(middle + 1u);
        } else {
            high = middle;
        }
    }
    uint16_t albums = 0u;
    while (low + albums < header->albums && album_starts()[low + albums] < end) {
        albums++;
    }
    return (MusicList){ .kind = MUSIC_LIST_ARTIST_ALBUMS, .first = low,
                        .count = (uint16_t)(albums + (albums > 1u ? 1u : 0u)) };
}

const char *MusicList_Text(const MusicList *list, size_t row) {
    if (row >= list->count) {
        return "";
    }
    switch (list->kind) {
        case MUSIC_LIST_ARTISTS:
            return text(tracks()[artist_starts()[row]].group);
        case MUSIC_LIST_ALBUMS:
            return text(tracks()[album_starts()[albums_by_name()[row]]].album);
        case MUSIC_LIST_ARTIST_ALBUMS:
            if (list->count > 1u) {
                if (row == 0u) {
                    return "All Songs";
                }
                row--;
            }
            return text(tracks()[album_starts()[list->first + row]].album);
        default:
            return text(tracks()[MusicList_Track(list, row)].title);
    }
}

MusicList MusicList_Open(const MusicList *list, size_t row) {
    if (row < list->count) {
        switch (list->kind) {
            case MUSIC_LIST_ARTISTS:
                return artist_albums((uint16_t)row);
            case MUSIC_LIST_ALBUMS:
                return album_tracks(albums_by_name()[row]);
            case MUSIC_LIST_ARTIST_ALBUMS: {
                if (list->count == 1u) {
                    return album_tracks(list->first);
                }
                if (row > 0u) {
                    return album_tracks((uint16_t)(list->first + row - 1u));
                }
                MusicList all = album_tracks(list->first);
                MusicList last = album_tracks((uint16_t)(list->first + list->count - 2u));
                all.count = (uint16_t)(last.first + last.count - all.first);
                return all;
            }
            default:
                break;
        }
    }
    return (MusicList){ .kind = MUSIC_LIST_TRACKS };
}

bool MusicList_IsPlayable(const MusicList *list) {
    return list->kind == MUSIC_LIST_TRACKS || list->kind == MUSIC_LIST_SONGS;
}

size_t MusicList_Track(const MusicList *list, size_t row) {
    return (list->kind == MUSIC_LIST_SONGS) ? songs_by_title()[row] : (size_t)list->first + row;
}
