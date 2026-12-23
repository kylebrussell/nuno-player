#include "nuno/music_catalog.h"

#include "nuno/filesystem.h"
#include "nuno/latin.h"
#include "nuno/library_cache.h"
#include "nuno/track_tags.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/*
 * The block holds, from the bottom up: the header, the tracks, then the lists of
 * track numbers and of places in other lists. Text is stored from the top down. A
 * piece of text is known by its distance from the end of the text, so when the
 * scan is done the text can be moved down to close the gap and the whole thing
 * saved in one piece. What is left at the top holds the playing order.
 */

#define CATALOG_VERSION 3u
#define PATH_SIZE       512u
#define MAX_DEPTH       8u
#define MAX_TRACKS      65000u
/* Room kept for each file's title, and its share of the other names. */
#define TEXT_PER_TRACK  40u
#define NAME_SLOTS      8192u
#define MAX_PLAYLISTS   50u
/* List entries set aside for each track, more than are ever needed at once, and
 * for playlists. */
#define ENTRIES_PER_TRACK 10u
#define QUEUE_BYTES(tracks) (((tracks) + CATALOG_QUEUE_EXTRA) * sizeof(uint16_t))

typedef uint32_t TextRef;

typedef struct {
    TextRef folder;
    TextRef file;
    TextRef title;
    TextRef artist;
    TextRef album;
    TextRef group; /* whose album it is; the artist unless the file says otherwise */
    TextRef genre;
    TextRef composer;
    uint16_t number; /* disc and track */
    uint16_t seconds;
    int16_t gain;    /* hundredths of a decibel */
} Track;

/* The lists, in the order in which they are stored. */
typedef enum {
    BY_TITLE,        /* tracks */
    BY_GENRE,        /* tracks that have one, by genre and then in album order */
    BY_COMPOSER,
    ARTISTS,         /* the first track of each */
    ALBUMS,
    ALBUMS_BY_NAME,  /* places in ALBUMS */
    GENRE_ARTISTS,   /* where in BY_GENRE each artist of a genre starts */
    GENRES,          /* where in GENRE_ARTISTS each genre starts */
    COMPOSERS,       /* where in BY_COMPOSER each starts */
    PLAYLISTS,       /* places in header.playlists, by name */
    PLAYLIST_SONGS,  /* the tracks of one playlist after another */
    LISTS
} ListId;

typedef struct {
    TextRef name;
    TextRef folder;
    TextRef file;
    uint16_t first; /* in PLAYLIST_SONGS */
    uint16_t count;
} Playlist;

typedef struct {
    uint32_t used; /* bytes to save, including this header */
    uint32_t text_end;
    uint32_t key;
    uint32_t start[LISTS + 1]; /* of each list, counted in entries */
    uint16_t tracks;
    uint16_t full;
    Playlist playlists[MAX_PLAYLISTS];
} Header;

static union {
    Header header;
    uint8_t bytes[NUNO_CATALOG_BYTES];
    uint32_t align;
} s_store;

static uint16_t s_on_the_go[ON_THE_GO_MAX];
static uint16_t s_on_the_go_count;

/* Only used while scanning. */
static struct {
    size_t text_size;
    uint32_t key;
    char path[PATH_SIZE];
    size_t root_length;
    unsigned depth;
    TextRef folder;
    unsigned playlists;
    MusicScanProgress progress;
    void *context;
    bool stopped;
    TextRef names[NAME_SLOTS]; /* artists, albums and folders already stored */
} s_scan;

static Track *tracks(void) {
    return (Track *)(void *)(s_store.bytes + sizeof(Header));
}

static uint16_t *list(ListId id) {
    return (uint16_t *)(void *)(tracks() + s_store.header.tracks) + s_store.header.start[id];
}

static uint16_t list_size(ListId id) {
    return (uint16_t)(s_store.header.start[id + 1] - s_store.header.start[id]);
}

/* Where entry `i` of a list of starts ends: where the next one starts, or at the
 * end of what it points into. */
static uint16_t end_of(ListId starts, uint16_t i, uint16_t total) {
    return (i + 1u < list_size(starts)) ? list(starts)[i + 1u] : total;
}

/* 0 stands for text there was no room for. */
static const char *text(TextRef ref) {
    return ref ? (const char *)s_store.bytes + s_store.header.text_end - ref : "";
}

/* --- Building --------------------------------------------------------- */

static size_t space_left(void) {
    size_t used = s_scan.text_size + sizeof(Header) + QUEUE_BYTES(s_store.header.tracks) +
                  s_store.header.tracks * (sizeof(Track) + ENTRIES_PER_TRACK * sizeof(uint16_t));
    return (used < s_store.header.text_end) ? s_store.header.text_end - used : 0u;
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

static bool has_ending(const char *name, const char *const *endings) {
    const char *dot = strrchr(name, '.');
    for (; dot && *endings; ++endings) {
        if (strcasecmp(dot + 1, *endings) == 0) {
            return true;
        }
    }
    return false;
}

static bool is_music(const char *name) {
    static const char *const endings[] = { "mp3", "m4a", "m4b", "flac", "wav", "aif", "aiff", "aifc", NULL };
    return has_ending(name, endings);
}

static bool is_playlist(const char *name) {
    static const char *const endings[] = { "m3u", "m3u8", NULL };
    return has_ending(name, endings);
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

/* Make the key depend on this file. Include both terminators so moving part of a
 * filename into the folder changes the cache key even when the size and timestamp
 * stay the same. */
static void note_file(const FileSystemEntry *entry) {
    const char *folder = text(s_scan.folder);
    s_scan.key = hash(s_scan.key, folder, strlen(folder) + 1u);
    s_scan.key = hash(s_scan.key, entry->name, strlen(entry->name) + 1u);
    s_scan.key = hash(s_scan.key, &entry->size, sizeof(entry->size));
    s_scan.key = hash(s_scan.key, &entry->modified, sizeof(entry->modified));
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
    if (is_playlist(entry->name) && s_scan.playlists < MAX_PLAYLISTS) {
        Playlist *playlist = &s_store.header.playlists[s_scan.playlists];
        playlist->folder = s_scan.folder;
        playlist->file = add_text(entry->name);
        s_scan.playlists += (playlist->file != 0u);
        note_file(entry);
        return true;
    }
    if (!is_music(entry->name)) {
        return true;
    }

    size_t needed = sizeof(Track) + (ENTRIES_PER_TRACK + 1u) * sizeof(uint16_t) +
                    strlen(entry->name) + 1u + TEXT_PER_TRACK;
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
    note_file(entry);

    if (s_scan.progress && !s_scan.progress(s_scan.context, s_store.header.tracks, 0u)) {
        s_store.header.tracks = 0u;
        s_scan.stopped = true;
        return false;
    }
    return true;
}

/* Put a file's full path in s_scan.path. */
static bool set_path(TextRef folder_ref, TextRef file) {
    const char *folder = text(folder_ref);
    int length = snprintf(s_scan.path + s_scan.root_length, sizeof(s_scan.path) - s_scan.root_length,
                          "/%s%s%s", folder, folder[0] ? "/" : "", text(file));
    return length > 0 && (size_t)length < sizeof(s_scan.path) - s_scan.root_length;
}

static void name_from_file(char *out, size_t size, const char *file) {
    TrackText_FromUtf8(out, size, file);
    char *dot = strrchr(out, '.');
    if (dot && dot != out) {
        *dot = '\0';
    }
}

/* Only as loud as the loudest sample allows. */
static int16_t safe_gain(const TrackTags *tags) {
    float gain = tags->has_gain ? tags->gain_db : 0.0f;
    if (gain > 0.0f) {
        float headroom = (tags->peak > 0.0f) ? -20.0f * log10f(tags->peak) : 0.0f;
        gain = (headroom < gain) ? headroom : gain;
        gain = (gain < 0.0f) ? 0.0f : gain;
    }
    gain = (gain < -30.0f) ? -30.0f : (gain > 30.0f) ? 30.0f : gain;
    return (int16_t)(gain * 100.0f);
}

static void read_track(Track *track) {
    static TrackTags tags; /* too big for a comfortable place on the stack */
    const char *folder = text(track->folder);

    if (!set_path(track->folder, track->file) || !TrackTags_Read(s_scan.path, &tags)) {
        memset(&tags, 0, sizeof(tags));
    }

    if (tags.title[0] == '\0') {
        name_from_file(tags.title, sizeof(tags.title), text(track->file));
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
    track->genre = tags.genre[0] ? add_name(tags.genre) : 0u;
    track->composer = tags.composer[0] ? add_name(tags.composer) : 0u;
    track->gain = safe_gain(&tags);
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
    int order = Latin_Compare(sort_key(x), sort_key(y));
    return order ? order : Latin_Compare(x, y);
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
    int order = compare_names(tracks()[list(ALBUMS)[a]].album, tracks()[list(ALBUMS)[b]].album);
    return order ? order : (int)a - (int)b;
}

/* Tracks are in album order already, so their numbers give the rest. */
static int compare_genres(const void *left, const void *right) {
    uint16_t a = *(const uint16_t *)left, b = *(const uint16_t *)right;
    int order = compare_names(tracks()[a].genre, tracks()[b].genre);
    return order ? order : (int)a - (int)b;
}

static int compare_composers(const void *left, const void *right) {
    uint16_t a = *(const uint16_t *)left, b = *(const uint16_t *)right;
    int order = compare_names(tracks()[a].composer, tracks()[b].composer);
    return order ? order : (int)a - (int)b;
}

static int compare_playlists(const void *left, const void *right) {
    uint16_t a = *(const uint16_t *)left, b = *(const uint16_t *)right;
    int order = compare_names(s_store.header.playlists[a].name, s_store.header.playlists[b].name);
    return order ? order : (int)a - (int)b;
}

static bool starts_artist(size_t i) {
    return i == 0u || compare_names(tracks()[i].group, tracks()[i - 1u].group) != 0;
}

static bool starts_album(size_t i) {
    return starts_artist(i) || compare_names(tracks()[i].album, tracks()[i - 1u].album) != 0;
}

/* Lists are filled one after the other: begin, add entries, and the next begins. */
static void begin_list(ListId id) {
    s_store.header.start[id + 1] = s_store.header.start[id];
}

static void add_entry(ListId id, size_t value) {
    list(id)[list_size(id)] = (uint16_t)value;
    s_store.header.start[id + 1]++;
}

static void sort_list(ListId id, int (*compare)(const void *, const void *)) {
    qsort(list(id), list_size(id), sizeof(uint16_t), compare);
}

/* --- Playlists -------------------------------------------------------- */

/* Turn a line of a playlist, which starts from the playlist's own folder, into a
 * path below the root. Windows programs write backslashes and drive letters. */
static bool resolve_path(const char *line, const char *folder, char *out, size_t size) {
    size_t length = 0u;
    out[0] = '\0';
    if (line[0] != '\0' && line[1] == ':') {
        line += 2;
    }
    if (line[0] != '/' && line[0] != '\\') {
        length = strlen(folder);
        if (length >= size) {
            return false;
        }
        memcpy(out, folder, length + 1u);
    }
    while (*line) {
        size_t part = strcspn(line, "/\\");
        if (part == 2u && line[0] == '.' && line[1] == '.') {
            char *slash = strrchr(out, '/');
            length = slash ? (size_t)(slash - out) : 0u;
        } else if (part > 0u && !(part == 1u && line[0] == '.')) {
            if (length + part + 2u > size) {
                return false;
            }
            if (length > 0u) {
                out[length++] = '/';
            }
            memcpy(out + length, line, part);
            length += part;
        }
        out[length] = '\0';
        line += part + (line[part] != '\0');
    }
    return length > 0u;
}

static bool find_file(char *path, size_t *found) {
    char *slash = strrchr(path, '/');
    const char *file = slash ? slash + 1 : path;
    if (slash) {
        *slash = '\0';
    }
    const char *folder = slash ? path : "";
    TextRef looked_at = 0u;
    bool same_folder = false;
    for (size_t i = 0u; i < s_store.header.tracks; ++i) {
        const Track *track = &tracks()[i];
        if (track->folder != looked_at) { /* seldom, in album order */
            looked_at = track->folder;
            same_folder = strcasecmp(text(looked_at), folder) == 0;
        }
        if (same_folder && strcasecmp(text(track->file), file) == 0) {
            *found = i;
            return true;
        }
    }
    return false;
}

/* Playlists written by old programs are not in UTF-8. */
static void to_utf8(char *out, size_t size, const char *line) {
    bool already = Latin_IsUtf8(line);
    size_t length = 0u;
    for (; *line && length + 4u < size; ++line) {
        if (already) {
            out[length++] = *line;
        } else {
            length += Latin_Encode((uint8_t)*line, out + length);
        }
    }
    out[length] = '\0';
}

static void read_playlist(Playlist *playlist) {
    static char line[PATH_SIZE], utf8[PATH_SIZE];
    playlist->first = list_size(PLAYLIST_SONGS);
    playlist->count = 0u;
    FILE *file = set_path(playlist->folder, playlist->file) ? fopen(s_scan.path, "rb") : NULL;
    if (!file) {
        return;
    }
    const size_t limit = s_store.header.tracks + CATALOG_QUEUE_EXTRA;
    while (playlist->count < limit && fgets(line, sizeof(line), file)) {
        line[strcspn(line, "\r\n")] = '\0';
        const char *start = line;
        if (memcmp(start, "\xEF\xBB\xBF", 3u) == 0) { /* a mark some editors add */
            start += 3;
        }
        size_t track;
        if (start[0] == '\0' || start[0] == '#') {
            continue;
        }
        to_utf8(utf8, sizeof(utf8), start);
        if (!resolve_path(utf8, text(playlist->folder), line, sizeof(line)) || !find_file(line, &track)) {
            continue;
        }
        const uint8_t *end = (const uint8_t *)(list(PLAYLIST_SONGS) + list_size(PLAYLIST_SONGS) + 1u);
        const uint8_t *text_start = s_store.bytes + s_store.header.text_end - s_scan.text_size;
        if (list_size(PLAYLIST_SONGS) == UINT16_MAX ||
            text_start < end || (size_t)(text_start - end) < QUEUE_BYTES(s_store.header.tracks)) {
            s_store.header.full = 1u;
            break;
        }
        add_entry(PLAYLIST_SONGS, track);
        playlist->count++;
    }
    fclose(file);
}

static void build_playlists(void) {
    char name[TRACK_TEXT_SIZE];
    begin_list(PLAYLISTS);
    for (uint16_t i = 0u; i < s_scan.playlists; ++i) {
        Playlist *playlist = &s_store.header.playlists[i];
        name_from_file(name, sizeof(name), text(playlist->file));
        playlist->name = add_text(name);
        add_entry(PLAYLISTS, i);
    }
    sort_list(PLAYLISTS, compare_playlists);
    begin_list(PLAYLIST_SONGS);
    for (uint16_t i = 0u; i < s_scan.playlists; ++i) {
        read_playlist(&s_store.header.playlists[i]);
    }
}

static void build_lists(void) {
    Header *header = &s_store.header;
    const uint16_t count = header->tracks;
    qsort(tracks(), count, sizeof(Track), compare_tracks);

    begin_list(BY_TITLE);
    for (size_t i = 0u; i < count; ++i) {
        add_entry(BY_TITLE, i);
    }
    sort_list(BY_TITLE, compare_titles);
    begin_list(BY_GENRE);
    for (size_t i = 0u; i < count; ++i) {
        if (tracks()[i].genre) add_entry(BY_GENRE, i);
    }
    sort_list(BY_GENRE, compare_genres);
    begin_list(BY_COMPOSER);
    for (size_t i = 0u; i < count; ++i) {
        if (tracks()[i].composer) add_entry(BY_COMPOSER, i);
    }
    sort_list(BY_COMPOSER, compare_composers);

    begin_list(ARTISTS);
    for (size_t i = 0u; i < count; ++i) {
        if (starts_artist(i)) add_entry(ARTISTS, i);
    }
    begin_list(ALBUMS);
    for (size_t i = 0u; i < count; ++i) {
        if (starts_album(i)) add_entry(ALBUMS, i);
    }
    begin_list(ALBUMS_BY_NAME);
    for (size_t i = 0u; i < list_size(ALBUMS); ++i) {
        add_entry(ALBUMS_BY_NAME, i);
    }
    sort_list(ALBUMS_BY_NAME, compare_albums);

    begin_list(GENRE_ARTISTS);
    for (size_t i = 0u; i < list_size(BY_GENRE); ++i) {
        const Track *track = &tracks()[list(BY_GENRE)[i]];
        const Track *before = i ? &tracks()[list(BY_GENRE)[i - 1u]] : NULL;
        if (!before || compare_names(track->genre, before->genre) != 0 ||
            compare_names(track->group, before->group) != 0) {
            add_entry(GENRE_ARTISTS, i);
        }
    }
    begin_list(GENRES);
    for (size_t i = 0u; i < list_size(GENRE_ARTISTS); ++i) {
        if (i == 0u || compare_names(tracks()[list(BY_GENRE)[list(GENRE_ARTISTS)[i]]].genre,
                                     tracks()[list(BY_GENRE)[list(GENRE_ARTISTS)[i - 1u]]].genre) != 0) {
            add_entry(GENRES, i);
        }
    }
    begin_list(COMPOSERS);
    for (size_t i = 0u; i < list_size(BY_COMPOSER); ++i) {
        if (i == 0u || compare_names(tracks()[list(BY_COMPOSER)[i]].composer,
                                     tracks()[list(BY_COMPOSER)[i - 1u]].composer) != 0) {
            add_entry(COMPOSERS, i);
        }
    }
    build_playlists();

    /* Close the gap between the lists and the text. */
    uint8_t *lists_end = (uint8_t *)(list(PLAYLIST_SONGS) + list_size(PLAYLIST_SONGS));
    memmove(lists_end, s_store.bytes + header->text_end - s_scan.text_size, s_scan.text_size);
    header->text_end = (uint32_t)(lists_end - s_store.bytes) + (uint32_t)s_scan.text_size;
    header->used = header->text_end;
    header->key = s_scan.key;
}

void MusicCatalog_Clear(void) {
    memset(&s_store.header, 0, sizeof(s_store.header));
    s_on_the_go_count = 0u;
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
        if (s_store.header.tracks == count &&
            s_store.header.used + QUEUE_BYTES(count) <= sizeof(s_store.bytes)) {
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

uint32_t MusicCatalog_Key(void) {
    return s_store.header.key;
}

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
        .gain_db = (float)track->gain / 100.0f,
    };
    return true;
}

/* The first album that starts at this track or later. */
static uint16_t first_album_from(uint16_t track) {
    uint16_t low = 0u, high = list_size(ALBUMS);
    while (low < high) {
        uint16_t middle = (uint16_t)((low + high) / 2u);
        if (list(ALBUMS)[middle] < track) {
            low = (uint16_t)(middle + 1u);
        } else {
            high = middle;
        }
    }
    return low;
}

uint32_t MusicCatalog_SongId(size_t index) {
    if (index >= s_store.header.tracks) {
        return 0u;
    }
    const char *folder = text(tracks()[index].folder), *file = text(tracks()[index].file);
    return hash(hash(2166136261u, folder, strlen(folder) + 1u), file, strlen(file));
}

size_t MusicCatalog_Album(size_t track) {
    return (size_t)first_album_from((uint16_t)(track + 1u)) - 1u;
}

bool MusicCatalog_FindSong(uint32_t id, size_t *track) {
    for (size_t i = 0u; i < s_store.header.tracks; ++i) {
        if (MusicCatalog_SongId(i) == id) {
            *track = i;
            return true;
        }
    }
    return false;
}

bool MusicCatalog_AddOnTheGo(size_t track) {
    if (track >= s_store.header.tracks || s_on_the_go_count >= ON_THE_GO_MAX) {
        return false;
    }
    s_on_the_go[s_on_the_go_count++] = (uint16_t)track;
    return true;
}

void MusicCatalog_ClearOnTheGo(void) {
    s_on_the_go_count = 0u;
}

uint16_t *MusicCatalog_QueueSpace(size_t *capacity) {
    size_t start = (s_store.header.used + 1u) & ~(size_t)1u;
    *capacity = s_store.header.tracks ? (sizeof(s_store.bytes) - start) / sizeof(uint16_t) : 0u;
    return (uint16_t *)(void *)(s_store.bytes + start);
}

MusicList MusicCatalog_List(MusicListKind kind) {
    size_t count;
    switch (kind) {
        case MUSIC_LIST_ON_THE_GO: count = s_on_the_go_count; break;
        case MUSIC_LIST_ARTISTS:   count = list_size(ARTISTS); break;
        case MUSIC_LIST_ALBUMS:
        case MUSIC_LIST_COVERS:    count = list_size(ALBUMS); break;
        case MUSIC_LIST_GENRES:    count = list_size(GENRES); break;
        case MUSIC_LIST_COMPOSERS: count = list_size(COMPOSERS); break;
        case MUSIC_LIST_PLAYLISTS: count = list_size(PLAYLISTS) + 1u; break;
        case MUSIC_LIST_TRACKS:
        case MUSIC_LIST_SONGS:     count = s_store.header.tracks; break;
        default:                   count = 0u; break; /* only MusicList_Open() has these */
    }
    return (MusicList){ .kind = kind, .first = 0u, .count = (uint16_t)count };
}

static MusicList album_tracks(uint16_t album) {
    uint16_t first = list(ALBUMS)[album];
    uint16_t end = end_of(ALBUMS, album, s_store.header.tracks);
    return (MusicList){ .kind = MUSIC_LIST_TRACKS, .first = first, .count = (uint16_t)(end - first) };
}

/* A list with "All Songs" on top when there is more than one entry. `first` is
 * the first entry; `count` counts rows. */
static MusicList with_all_songs(MusicListKind kind, uint16_t first, uint16_t end) {
    uint16_t entries = (uint16_t)(end - first);
    return (MusicList){ .kind = kind, .first = first,
                        .count = (uint16_t)(entries + (entries > 1u ? 1u : 0u)) };
}

/* The entry behind a row of such a list. False for "All Songs". */
static bool entry_of(const MusicList *rows, size_t row, uint16_t *entry) {
    if (rows->count == 1u) {
        *entry = rows->first;
        return true;
    }
    *entry = (uint16_t)(rows->first + row - 1u);
    return row > 0u;
}

const char *MusicList_Text(const MusicList *rows, size_t row) {
    uint16_t entry;
    if (row >= rows->count) {
        return "";
    }
    switch (rows->kind) {
        case MUSIC_LIST_ARTISTS:
            return text(tracks()[list(ARTISTS)[row]].group);
        case MUSIC_LIST_ALBUMS:
        case MUSIC_LIST_COVERS:
            return text(tracks()[MusicList_Track(rows, row)].album);
        case MUSIC_LIST_ARTIST_ALBUMS:
            return entry_of(rows, row, &entry) ? text(tracks()[list(ALBUMS)[entry]].album) : "All Songs";
        case MUSIC_LIST_GENRES:
            return text(tracks()[list(BY_GENRE)[list(GENRE_ARTISTS)[list(GENRES)[row]]]].genre);
        case MUSIC_LIST_GENRE_ARTISTS:
            return entry_of(rows, row, &entry)
                       ? text(tracks()[list(BY_GENRE)[list(GENRE_ARTISTS)[entry]]].group) : "All Songs";
        case MUSIC_LIST_COMPOSERS:
            return text(tracks()[list(BY_COMPOSER)[list(COMPOSERS)[row]]].composer);
        case MUSIC_LIST_PLAYLISTS:
            return (row < list_size(PLAYLISTS))
                       ? text(s_store.header.playlists[list(PLAYLISTS)[row]].name) : "On-The-Go";
        default:
            return text(tracks()[MusicList_Track(rows, row)].title);
    }
}

char MusicList_Letter(const MusicList *rows, size_t row) {
    if (row >= rows->count ||
        (rows->kind != MUSIC_LIST_SONGS && rows->kind != MUSIC_LIST_ARTISTS &&
         rows->kind != MUSIC_LIST_ALBUMS && rows->kind != MUSIC_LIST_COMPOSERS)) {
        return 0;
    }
    char letter = Latin_FiledUnder(sort_key(MusicList_Text(rows, row)));
    return letter ? letter : '#';
}

static MusicList genre_songs(uint16_t first_artist, uint16_t last_artist) {
    uint16_t first = list(GENRE_ARTISTS)[first_artist];
    uint16_t end = end_of(GENRE_ARTISTS, last_artist, list_size(BY_GENRE));
    return (MusicList){ .kind = MUSIC_LIST_GENRE_SONGS, .first = first, .count = (uint16_t)(end - first) };
}

MusicList MusicList_Open(const MusicList *rows, size_t row) {
    uint16_t entry;
    const uint16_t i = (uint16_t)row;
    if (row >= rows->count) {
        return (MusicList){ .kind = MUSIC_LIST_TRACKS };
    }
    switch (rows->kind) {
        case MUSIC_LIST_ARTISTS:
            return with_all_songs(MUSIC_LIST_ARTIST_ALBUMS, first_album_from(list(ARTISTS)[i]),
                                  first_album_from(end_of(ARTISTS, i, s_store.header.tracks)));
        case MUSIC_LIST_ALBUMS:
            return album_tracks(list(ALBUMS_BY_NAME)[i]);
        case MUSIC_LIST_COVERS:
            return album_tracks(i);
        case MUSIC_LIST_ARTIST_ALBUMS: {
            if (entry_of(rows, row, &entry)) {
                return album_tracks(entry);
            }
            MusicList all = album_tracks(rows->first);
            MusicList last = album_tracks((uint16_t)(rows->first + rows->count - 2u));
            all.count = (uint16_t)(last.first + last.count - all.first);
            return all;
        }
        case MUSIC_LIST_GENRES:
            return with_all_songs(MUSIC_LIST_GENRE_ARTISTS, list(GENRES)[i],
                                  end_of(GENRES, i, list_size(GENRE_ARTISTS)));
        case MUSIC_LIST_GENRE_ARTISTS:
            return entry_of(rows, row, &entry)
                       ? genre_songs(entry, entry)
                       : genre_songs(rows->first, (uint16_t)(rows->first + rows->count - 2u));
        case MUSIC_LIST_COMPOSERS: {
            uint16_t first = list(COMPOSERS)[i];
            uint16_t end = end_of(COMPOSERS, i, list_size(BY_COMPOSER));
            return (MusicList){ .kind = MUSIC_LIST_COMPOSER_SONGS, .first = first,
                                .count = (uint16_t)(end - first) };
        }
        case MUSIC_LIST_PLAYLISTS: {
            if (row == list_size(PLAYLISTS)) {
                return MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
            }
            const Playlist *playlist = &s_store.header.playlists[list(PLAYLISTS)[i]];
            return (MusicList){ .kind = MUSIC_LIST_PLAYLIST_SONGS, .first = playlist->first,
                                .count = playlist->count };
        }
        default:
            return (MusicList){ .kind = MUSIC_LIST_TRACKS };
    }
}

/* Lists are also stored, so one may not be from this catalog. */
static size_t at(ListId name, size_t i) {
    return i < list_size(name) ? list(name)[i] : 0u;
}

bool MusicList_IsPlayable(const MusicList *rows) {
    return rows->kind <= MUSIC_LIST_ON_THE_GO;
}

size_t MusicList_Track(const MusicList *rows, size_t row) {
    const size_t i = rows->first + row;
    switch (rows->kind) {
        case MUSIC_LIST_SONGS:          return at(BY_TITLE, i);
        case MUSIC_LIST_GENRE_SONGS:    return at(BY_GENRE, i);
        case MUSIC_LIST_COMPOSER_SONGS: return at(BY_COMPOSER, i);
        case MUSIC_LIST_PLAYLIST_SONGS: return at(PLAYLIST_SONGS, i);
        case MUSIC_LIST_ON_THE_GO:      return i < s_on_the_go_count ? s_on_the_go[i] : 0u;
        case MUSIC_LIST_COVERS:         return at(ALBUMS, i);
        case MUSIC_LIST_ALBUMS:         return at(ALBUMS, at(ALBUMS_BY_NAME, i));
        default:                        return i;
    }
}
