#include "nuno/latin.h"
#include "nuno/library_cache.h"
#include "nuno/music_catalog.h"
#include "nuno/track_tags.h"
#include "unity.h"

#include <ftw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ROOT "nuno_test_music"

/* --- A cache that remembers one catalog, like the device's ------------ */

static uint8_t s_cache[NUNO_CATALOG_BYTES];
static size_t s_cache_size;
static uint32_t s_cache_key;
static int s_hits, s_saves;

bool LibraryCache_Load(uint32_t key, void *data, size_t capacity) {
    if (s_cache_size == 0 || key != s_cache_key || s_cache_size > capacity) {
        return false;
    }
    memcpy(data, s_cache, s_cache_size);
    s_hits++;
    return true;
}

void LibraryCache_Save(uint32_t key, const void *data, size_t size) {
    TEST_ASSERT_LESS_OR_EQUAL(sizeof(s_cache), size);
    memcpy(s_cache, data, size);
    s_cache_size = size;
    s_cache_key = key;
    s_saves++;
}

/* --- Making files ----------------------------------------------------- */

typedef struct {
    uint8_t data[400000];
    size_t size;
} Bytes;

static Bytes s_file, s_tag;

static void add(Bytes *bytes, const void *data, size_t size) {
    TEST_ASSERT_TRUE(bytes->size + size <= sizeof(bytes->data));
    memcpy(bytes->data + bytes->size, data, size);
    bytes->size += size;
}

static void add_number(Bytes *bytes, uint32_t value, int count, int bits, bool little) {
    for (int i = 0; i < count; ++i) {
        int shift = bits * (little ? i : count - 1 - i);
        uint8_t byte = (uint8_t)((value >> shift) & ((1u << bits) - 1u));
        add(bytes, &byte, 1);
    }
}

static void add_frame(int version, const char *id, const void *data, size_t size) {
    add(&s_tag, id, strlen(id));
    add_number(&s_tag, (uint32_t)size, version == 2 ? 3 : 4, version == 4 ? 7 : 8, false);
    if (version > 2) {
        add(&s_tag, "\0\0", 2);
    }
    add(&s_tag, data, size);
}

/* Encoding 0 is Latin-1, 3 is UTF-8. */
static void add_text(int version, const char *id, char encoding, const char *text) {
    char data[300];
    data[0] = encoding;
    strcpy(data + 1, text);
    add_frame(version, id, data, strlen(text) + 1);
}

static void finish_tag(int version, uint8_t flags) {
    uint8_t header[6] = { 'I', 'D', '3', (uint8_t)version, 0, flags };
    s_file.size = 0;
    add(&s_file, header, sizeof(header));
    add_number(&s_file, (uint32_t)s_tag.size, 4, 7, false);
    add(&s_file, s_tag.data, s_tag.size);
    s_tag.size = 0;
}

/* Silent 128 kbit/s, 44.1 kHz stereo frames. */
static void add_audio(int frames) {
    uint8_t frame[417] = { 0xFF, 0xFB, 0x90, 0x00 };
    for (int i = 0; i < frames; ++i) {
        add(&s_file, frame, sizeof(frame));
    }
}

static void save(const char *path) {
    char folder[300];
    for (const char *slash = strchr(path, '/'); slash; slash = strchr(slash + 1, '/')) {
        snprintf(folder, sizeof(folder), "%.*s", (int)(slash - path), path);
        (void)mkdir(folder, 0755);
    }
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    TEST_ASSERT_EQUAL(s_file.size, fwrite(s_file.data, 1, s_file.size, file));
    fclose(file);
    s_file.size = 0;
}

static void song(const char *path, const char *title, const char *artist, const char *album,
                 const char *album_artist, const char *track) {
    add_text(3, "TIT2", 3, title);
    add_text(3, "TPE1", 3, artist);
    add_text(3, "TALB", 3, album);
    if (album_artist) add_text(3, "TPE2", 3, album_artist);
    if (track) add_text(3, "TRCK", 0, track);
    finish_tag(3, 0);
    add_audio(20);
    save(path);
}

static int remove_entry(const char *path, const struct stat *info, int type, struct FTW *walk) {
    (void)info; (void)type; (void)walk;
    return remove(path);
}

static void clean(void) {
    (void)nftw(ROOT, remove_entry, 8, FTW_DEPTH | FTW_PHYS);
}

void setUp(void) {
    clean();
    TEST_ASSERT_EQUAL(0, mkdir(ROOT, 0755));
    s_file.size = s_tag.size = 0;
    s_cache_size = 0;
    s_hits = s_saves = 0;
}
void tearDown(void) {
    clean();
    MusicCatalog_Clear();
}

/* --- Tags ------------------------------------------------------------- */

static TrackTags read_back(void) {
    TrackTags tags;
    save(ROOT "/one.mp3");
    TEST_ASSERT_TRUE(TrackTags_Read(ROOT "/one.mp3", &tags));
    return tags;
}

static void test_id3_versions(void) {
    static const char *const ids[3][6] = {
        { "TT2", "TP1", "TAL", "TP2", "TRK", "TPA" },
        { "TIT2", "TPE1", "TALB", "TPE2", "TRCK", "TPOS" },
        { "TIT2", "TPE1", "TALB", "TPE2", "TRCK", "TPOS" },
    };
    static const char *const text[6] = { "Title", "Artist", "Album", "Album Artist", "7/12", "2/3" };
    for (int version = 2; version <= 4; ++version) {
        for (int i = 0; i < 6; ++i) {
            add_text(version, ids[version - 2][i], 0, text[i]);
        }
        add(&s_tag, "\0\0\0\0\0\0\0\0\0\0\0\0", 12); /* padding */
        finish_tag(version, 0);
        add_audio(383); /* 10.005 s */
        TrackTags tags = read_back();
        TEST_ASSERT_EQUAL_STRING("Title", tags.title);
        TEST_ASSERT_EQUAL_STRING("Artist", tags.artist);
        TEST_ASSERT_EQUAL_STRING("Album", tags.album);
        TEST_ASSERT_EQUAL_STRING("Album Artist", tags.album_artist);
        TEST_ASSERT_EQUAL(7, tags.track);
        TEST_ASSERT_EQUAL(2, tags.disc);
        TEST_ASSERT_EQUAL(10, tags.seconds);
    }
}

static void test_text_is_reduced_to_what_the_font_has(void) {
    add_text(4, "TIT2", 3, "Déjà Vu – “Ünïcode”… 東京");
    add_text(4, "TPE1", 0, "Bj\xF6rk \x93live\x94");
    static const uint8_t utf16[] = { 1, 0xFF, 0xFE, 'S', 0, 'i', 0, 'g', 0, 'u', 0, 'r', 0, 0x20, 0,
                                     'R', 0, 0xF3, 0, 's', 0, 0, 0 };
    add_frame(4, "TALB", utf16, sizeof(utf16));
    static const uint8_t utf16be[] = { 2, 0, 'B', 0, 'E' };
    add_frame(4, "TPE2", utf16be, sizeof(utf16be));
    finish_tag(4, 0);
    add_audio(20);
    TrackTags tags = read_back();
    TEST_ASSERT_EQUAL_STRING("Déjà Vu - \"Ünïcode\"... ??", tags.title);
    TEST_ASSERT_EQUAL_STRING("Björk \"live\"", tags.artist);
    TEST_ASSERT_EQUAL_STRING("Sigur Rós", tags.album);
    TEST_ASSERT_EQUAL_STRING("BE", tags.album_artist);
}

static void test_letters_with_accents(void) {
    char out[4];
    for (uint32_t c = 0xC0; c < 0x180; ++c) {
        const char *text = out;
        size_t length = Latin_Encode(c, out);
        out[length] = '\0';
        TEST_ASSERT_EQUAL(c, Latin_Next(&text));
        TEST_ASSERT_EQUAL_PTR(out + length, text);
    }
    TEST_ASSERT_EQUAL(0, Latin_Compare("Éclair", "eclair"));
    TEST_ASSERT_LESS_THAN(0, Latin_Compare("Échange", "Eclair"));
    TEST_ASSERT_LESS_THAN(0, Latin_Compare("Éclair", "Edge"));
    TEST_ASSERT_GREATER_THAN(0, Latin_Compare("Zoë", "Øst"));
    TEST_ASSERT_GREATER_THAN(0, Latin_Compare("ab", "a"));
    TEST_ASSERT_EQUAL('E', Latin_FiledUnder("Éclair"));
    TEST_ASSERT_EQUAL('Z', Latin_FiledUnder("zoë"));
    TEST_ASSERT_EQUAL(0, Latin_FiledUnder("99 Luftballons"));
    TEST_ASSERT_EQUAL(0, Latin_FiledUnder(""));
}

/* A Mac writes file names with the accent as a character of its own. */
static void test_accents_written_separately(void) {
    add_text(4, "TIT2", 3, "Cafe\xCC\x81 A\xCC\x8Angstro\xCC\x88m x\xCC\x81");
    finish_tag(4, 0);
    add_audio(20);
    TEST_ASSERT_EQUAL_STRING("Café Ångström x", read_back().title);
}

static void test_cover_art_before_the_title(void) {
    static uint8_t art[300000];
    memset(art, 0xFF, sizeof(art)); /* full of things that look like MP3 frames */
    for (int version = 3; version <= 4; ++version) {
        add_frame(version, "APIC", art, sizeof(art));
        add_text(version, "TIT2", 0, "After the art");
        finish_tag(version, 0);
        size_t start = s_file.size;
        add_audio(200);
        TrackTags tags = read_back();
        TEST_ASSERT_EQUAL_STRING("After the art", tags.title);
        TEST_ASSERT_EQUAL(5, tags.seconds);
        FILE *file = fopen(ROOT "/one.mp3", "rb");
        TEST_ASSERT_EQUAL(start, TrackTags_AudioOffset(file));
        fclose(file);
    }
}

/* iTunes wrote version 2.4 with version 2.3's frame sizes for years. */
static void test_itunes_frame_sizes(void) {
    static uint8_t art[500];
    add(&s_tag, "APIC", 4);
    add_number(&s_tag, sizeof(art), 4, 8, false);
    add(&s_tag, "\0\0", 2);
    add(&s_tag, art, sizeof(art));
    add_text(4, "TIT2", 0, "Found");
    finish_tag(4, 0);
    add_audio(20);
    TEST_ASSERT_EQUAL_STRING("Found", read_back().title);
}

static void test_unsynchronised_tag(void) {
    static const uint8_t art[] = { 0xFF, 0x00, 0xE0, 0xFF, 0x00, 0x00 }; /* FF E0 FF 00 */
    add(&s_tag, "APIC", 4);
    add_number(&s_tag, 4, 4, 8, false);
    add(&s_tag, "\0\0", 2);
    add(&s_tag, art, sizeof(art));
    add_text(3, "TIT2", 0, "Synced");
    finish_tag(3, 0x80);
    add_audio(20);
    TEST_ASSERT_EQUAL_STRING("Synced", read_back().title);
}

static void test_id3v1(void) {
    add_audio(383);
    char tag[128] = "TAGOld title";
    strcpy(tag + 33, "Old artist");
    strcpy(tag + 63, "Old album");
    tag[126] = 9;
    add(&s_file, tag, sizeof(tag));
    TrackTags tags = read_back();
    TEST_ASSERT_EQUAL_STRING("Old title", tags.title);
    TEST_ASSERT_EQUAL_STRING("Old artist", tags.artist);
    TEST_ASSERT_EQUAL_STRING("Old album", tags.album);
    TEST_ASSERT_EQUAL(9, tags.track);
    TEST_ASSERT_EQUAL(10, tags.seconds);
}

static void test_variable_bitrate_length_comes_from_the_header(void) {
    add_audio(1);
    memcpy(s_file.data + 36, "Xing\0\0\0\1\0\0\x2C\xDF", 12); /* 11487 frames: 300.07 s */
    add_audio(5);
    TEST_ASSERT_EQUAL(300, read_back().seconds);
}

static void make_flac(void) {
    static const char *const comments[] = {
        "title=Fugue", "ARTIST=First", "ARTIST=Second", "Album=Works", "TRACKNUMBER=04",
        "COMPILATION=1", "nonsense",
    };
    add(&s_file, "fLaC\0\0\0\x22", 8);
    uint8_t info[34] = {0};
    info[10] = 48000 >> 12; info[11] = (48000 >> 4) & 0xFF; info[12] = 1 << 1;
    uint32_t samples = 48000 * 125;
    for (int i = 0; i < 4; ++i) info[14 + i] = (uint8_t)(samples >> (24 - 8 * i));
    add(&s_file, info, sizeof(info));
    add_number(&s_tag, 4, 4, 8, true);
    add(&s_tag, "test", 4);
    add_number(&s_tag, sizeof(comments) / sizeof(comments[0]), 4, 8, true);
    for (size_t i = 0; i < sizeof(comments) / sizeof(comments[0]); ++i) {
        add_number(&s_tag, (uint32_t)strlen(comments[i]), 4, 8, true);
        add(&s_tag, comments[i], strlen(comments[i]));
    }
    add(&s_file, "\x84", 1);
    add_number(&s_file, (uint32_t)s_tag.size, 3, 8, false);
    add(&s_file, s_tag.data, s_tag.size);
    s_tag.size = 0;
}

static void test_flac_comments(void) {
    make_flac();
    TrackTags tags = read_back();
    TEST_ASSERT_EQUAL_STRING("Fugue", tags.title);
    TEST_ASSERT_EQUAL_STRING("First", tags.artist);
    TEST_ASSERT_EQUAL_STRING("Works", tags.album);
    TEST_ASSERT_EQUAL(4, tags.track);
    TEST_ASSERT_TRUE(tags.compilation);
    TEST_ASSERT_EQUAL(125, tags.seconds);
}

static bool terminated(const char *text) {
    return memchr(text, '\0', TRACK_TEXT_SIZE) != NULL;
}

/* Damaged files must be harmless. The sanitizers do most of the checking. */
static void test_damaged_tags(void) {
    srand(1);
    for (int round = 0; round < 3000; ++round) {
        if (round % 4 == 3) {
            make_flac();
        } else {
            int version = 2 + round % 4;
            add_text(version, version == 2 ? "TT2" : "TIT2", (char)(rand() % 5), "A title of some length");
            add_text(version, version == 2 ? "TP1" : "TPE1", 0, "Someone");
            finish_tag(version, (uint8_t)(rand() % 4 ? 0 : rand()));
            add_audio(3);
        }
        for (int i = rand() % 6; i >= 0; --i) {
            size_t near = s_file.size < 120 ? s_file.size : 120;
            s_file.data[4 + (size_t)rand() % (near - 4)] = (uint8_t)(rand() % 3 ? rand() : 0xFF);
        }
        if (rand() % 3 == 0) {
            s_file.size = (size_t)rand() % s_file.size;
        }
        save(ROOT "/one.mp3");
        TrackTags tags;
        (void)TrackTags_Read(ROOT "/one.mp3", &tags);
        TEST_ASSERT_TRUE(terminated(tags.title) && terminated(tags.artist) &&
                         terminated(tags.album) && terminated(tags.album_artist));
    }
}

/* --- Catalog ---------------------------------------------------------- */

static void assert_rows(MusicList list, const char *const *expected, size_t count) {
    TEST_ASSERT_EQUAL(count, list.count);
    for (size_t i = 0; i < count; ++i) {
        TEST_ASSERT_EQUAL_STRING(expected[i], MusicList_Text(&list, i));
    }
}
#define ASSERT_ROWS(list, ...) do { \
        const char *const rows[] = { __VA_ARGS__ }; \
        assert_rows(list, rows, sizeof(rows) / sizeof(rows[0])); \
    } while (0)

static void make_library(void) {
    song(ROOT "/a/2.mp3", "Come Together", "The Beatles", "Abbey Road", NULL, "1/17");
    song(ROOT "/a/1.mp3", "Something", "the beatles", "Abbey Road", NULL, "2/17");
    song(ROOT "/a/help.MP3", "Help!", "The Beatles", "Help!", NULL, "1");
    song(ROOT "/b/x.mp3", "Aja", "Steely Dan", "Aja", NULL, "2");
    song(ROOT "/b/y.mp3", "Black Cow", "Steely Dan", "Aja", NULL, "1");
    song(ROOT "/mix/1.mp3", "One", "Someone", "Hits", "Various Artists", "1");
    song(ROOT "/mix/2.mp3", "Two", "Other", "Hits", "Various Artists", "2");
    add_audio(20);
    save(ROOT "/Untitled Folder/no tags.mp3");
    add(&s_file, "not music", 9);
    save(ROOT "/notes.txt");
    add_audio(20);
    save(ROOT "/.hidden.mp3");
}

static void test_lists(void) {
    make_library();
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_EQUAL(8, MusicCatalog_TrackCount());
    TEST_ASSERT_FALSE(MusicCatalog_IsFull());

    ASSERT_ROWS(MusicCatalog_List(MUSIC_LIST_SONGS), "Aja", "Black Cow", "Come Together", "Help!",
                "no tags", "One", "Something", "Two");
    MusicList albums = MusicCatalog_List(MUSIC_LIST_ALBUMS);
    ASSERT_ROWS(albums, "Abbey Road", "Aja", "Help!", "Hits", "Untitled Folder");
    ASSERT_ROWS(MusicList_Open(&albums, 1), "Black Cow", "Aja");

    MusicList artists = MusicCatalog_List(MUSIC_LIST_ARTISTS);
    ASSERT_ROWS(artists, "The Beatles", "Steely Dan", "Unknown Artist", "Various Artists");
    TEST_ASSERT_FALSE(MusicList_IsPlayable(&artists));
    MusicList beatles = MusicList_Open(&artists, 0);
    ASSERT_ROWS(beatles, "All Songs", "Abbey Road", "Help!");
    ASSERT_ROWS(MusicList_Open(&beatles, 0), "Come Together", "Something", "Help!");
    ASSERT_ROWS(MusicList_Open(&beatles, 2), "Help!");
    MusicList dan = MusicList_Open(&artists, 1);
    ASSERT_ROWS(dan, "Aja");
    ASSERT_ROWS(MusicList_Open(&dan, 0), "Black Cow", "Aja");

    MusicList mix = MusicList_Open(&albums, 3);
    TEST_ASSERT_TRUE(MusicList_IsPlayable(&mix));
    MusicLibraryTrack track;
    TEST_ASSERT_TRUE(MusicCatalog_GetTrack(MusicList_Track(&mix, 1), &track));
    TEST_ASSERT_EQUAL_STRING("Other", track.artist);
    TEST_ASSERT_EQUAL_STRING("mix", track.folder);
    TEST_ASSERT_EQUAL_STRING("2.mp3", track.filename);
}

static void test_an_unchanged_card_is_not_read_again(void) {
    make_library();
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_EQUAL(1, s_hits);
    TEST_ASSERT_EQUAL(1, s_saves);
    MusicList artists = MusicCatalog_List(MUSIC_LIST_ARTISTS);
    ASSERT_ROWS(artists, "The Beatles", "Steely Dan", "Unknown Artist", "Various Artists");

    song(ROOT "/b/x.mp3", "Peg and a longer title", "Steely Dan", "Aja", NULL, "2");
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_EQUAL(1, s_hits);
    TEST_ASSERT_EQUAL(2, s_saves);
    MusicList songs = MusicCatalog_List(MUSIC_LIST_SONGS);
    TEST_ASSERT_EQUAL_STRING("Peg and a longer title", MusicList_Text(&songs, 5));
}

static size_t s_done, s_total;
static bool stop_at_three(void *context, size_t done, size_t total) {
    (void)context;
    s_done = done;
    s_total = total;
    return !(total > 0 && done == 3);
}

static void test_scan_can_be_stopped(void) {
    make_library();
    TEST_ASSERT_FALSE(MusicCatalog_Scan(ROOT, stop_at_three, NULL));
    TEST_ASSERT_EQUAL(3, s_done);
    TEST_ASSERT_EQUAL(8, s_total);
    TEST_ASSERT_EQUAL(0, MusicCatalog_TrackCount());
    TEST_ASSERT_EQUAL(0, MusicCatalog_List(MUSIC_LIST_ARTISTS).count);
}

/* The tests run with a very small catalog. */
static void test_more_music_than_fits(void) {
    char path[300], title[80], artist[80];
    for (int i = 0; i < 200; ++i) {
        snprintf(path, sizeof(path), ROOT "/folder %d with a fairly long name/track %d.mp3", i % 23, i);
        snprintf(title, sizeof(title), "%.*s %d", 5 + i % 50, "A title that goes on and on, far past what is usual", i);
        snprintf(artist, sizeof(artist), "Artist number %d and all their many many friends", i);
        song(path, title, artist, artist, NULL, NULL);
    }
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_TRUE(MusicCatalog_IsFull());
    size_t count = MusicCatalog_TrackCount();
    TEST_ASSERT_TRUE(count > 40 && count < 200);
    for (int kind = MUSIC_LIST_TRACKS; kind <= MUSIC_LIST_PLAYLISTS; ++kind) {
        MusicList list = MusicCatalog_List((MusicListKind)kind);
        TEST_ASSERT_TRUE(list.count <= count);
        for (size_t row = 0; row < list.count; ++row) {
            TEST_ASSERT_TRUE(strlen(MusicList_Text(&list, row)) < TRACK_TEXT_SIZE);
        }
    }
    for (size_t i = 0; i < count; ++i) { /* every one of them can be opened */
        MusicLibraryTrack track;
        TEST_ASSERT_TRUE(MusicCatalog_GetTrack(i, &track));
        snprintf(path, sizeof(path), ROOT "/%s/%s", track.folder, track.filename);
        TEST_ASSERT_EQUAL_MESSAGE(0, access(path, R_OK), path);
        TEST_ASSERT_TRUE(track.title[0] != '\0');
    }
}

static void test_empty_and_missing_folders(void) {
    TEST_ASSERT_FALSE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_FALSE(MusicCatalog_Scan(ROOT "/nowhere", NULL, NULL));
    MusicList songs = MusicCatalog_List(MUSIC_LIST_SONGS);
    TEST_ASSERT_EQUAL(0, songs.count);
    TEST_ASSERT_EQUAL_STRING("", MusicList_Text(&songs, 0));
}

static void test_sample_music(void) {
    TEST_ASSERT_TRUE(MusicCatalog_Scan(NUNO_SAMPLE_MUSIC, NULL, NULL));
    TEST_ASSERT_EQUAL(4, MusicCatalog_TrackCount());
    for (size_t i = 0; i < 4; ++i) {
        MusicLibraryTrack track;
        TEST_ASSERT_TRUE(MusicCatalog_GetTrack(i, &track));
        printf("  %s | %s | %s | %u s\n", track.artist, track.album, track.title,
               (unsigned)track.duration_seconds);
        TEST_ASSERT_TRUE(track.duration_seconds > 60);
    }
}

static void test_cache_distinguishes_folder_and_file(void) {
    song(ROOT "/example.mp3", "One", "Author", "Title", NULL, "1");
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_EQUAL(0, mkdir(ROOT "/ex", 0755));
    TEST_ASSERT_EQUAL(0, rename(ROOT "/example.mp3", ROOT "/ex/ample.mp3"));
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_EQUAL(0, s_hits);
    MusicLibraryTrack track;
    TEST_ASSERT_TRUE(MusicCatalog_GetTrack(0, &track));
    TEST_ASSERT_EQUAL_STRING("ex", track.folder);
    TEST_ASSERT_EQUAL_STRING("ample.mp3", track.filename);
}

static void test_artist_sorting_keeps_distinct_names(void) {
    song(ROOT "/one.mp3", "One", "The Band", "Live", NULL, "1");
    song(ROOT "/two.mp3", "Two", "Band", "Live", NULL, "2");
    song(ROOT "/three.mp3", "Three", "Band", "The Live", NULL, "1");
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    MusicList artists = MusicCatalog_List(MUSIC_LIST_ARTISTS);
    ASSERT_ROWS(artists, "Band", "The Band");
    MusicList band = MusicList_Open(&artists, 0);
    ASSERT_ROWS(band, "All Songs", "Live", "The Live");
    ASSERT_ROWS(MusicList_Open(&band, 0), "Two", "Three");
    ASSERT_ROWS(MusicList_Open(&artists, 1), "Live");
    ASSERT_ROWS(MusicCatalog_List(MUSIC_LIST_ALBUMS), "Live", "Live", "The Live");
}

static void playlist(const char *path, const char *text) {
    add(&s_file, text, strlen(text));
    save(path);
}

static void test_playlists(void) {
    make_library();
    playlist(ROOT "/Evening.m3u8", "\xEF\xBB\xBF#EXTM3U\r\n#EXTINF:12,Someone - One\r\nmix/1.mp3\r\n"
             "b\\y.mp3\r\n\r\nb/gone.mp3\r\n  ../outside.mp3\r\n./a/../a/HELP.mp3\r\nmix/1.mp3");
    playlist(ROOT "/mix/Backwards.m3u", "2.mp3\n1.mp3\n");
    playlist(ROOT "/Empty.m3u", "# nothing\n");
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_EQUAL(8, MusicCatalog_TrackCount());
    for (int round = 0; round < 2; ++round) { /* the second time from the cache */
        MusicList playlists = MusicCatalog_List(MUSIC_LIST_PLAYLISTS);
        TEST_ASSERT_FALSE(MusicList_IsPlayable(&playlists));
        TEST_ASSERT_EQUAL_STRING("Backwards", MusicList_Text(&playlists, 0));
        TEST_ASSERT_EQUAL_STRING("On-The-Go", MusicList_Text(&playlists, playlists.count - 1u));
        MusicList backwards = MusicList_Open(&playlists, 0);
        TEST_ASSERT_TRUE(MusicList_IsPlayable(&backwards));
        ASSERT_ROWS(backwards, "Two", "One");
        size_t evening = 0;
        while (strcmp(MusicList_Text(&playlists, evening), "Evening") != 0) {
            TEST_ASSERT_LESS_THAN(playlists.count, ++evening);
        }
        ASSERT_ROWS(MusicList_Open(&playlists, evening), "One", "Black Cow", "Help!", "One");
        TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
        TEST_ASSERT_EQUAL(round + 1, s_hits);
    }
    /* A changed playlist is noticed, although no song did. */
    playlist(ROOT "/mix/Backwards.m3u", "2.mp3\n");
    uint32_t key = MusicCatalog_Key();
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    TEST_ASSERT_TRUE(key != MusicCatalog_Key());
    MusicList playlists = MusicCatalog_List(MUSIC_LIST_PLAYLISTS);
    ASSERT_ROWS(MusicList_Open(&playlists, 0), "Two");
}

static void test_on_the_go_list(void) {
    make_library();
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    MusicList songs = MusicCatalog_List(MUSIC_LIST_SONGS);
    TEST_ASSERT_EQUAL(0, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
    TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(MusicList_Track(&songs, 3)));
    TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(MusicList_Track(&songs, 0)));
    MusicList picked = MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
    TEST_ASSERT_TRUE(MusicList_IsPlayable(&picked));
    ASSERT_ROWS(picked, "Help!", "Aja");
    TEST_ASSERT_FALSE(MusicCatalog_AddOnTheGo(8)); /* no such song */
    size_t count = 2;
    while (count <= ON_THE_GO_MAX && MusicCatalog_AddOnTheGo(1)) count++;
    TEST_ASSERT_EQUAL(ON_THE_GO_MAX, count);
    TEST_ASSERT_EQUAL(ON_THE_GO_MAX, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
    MusicCatalog_ClearOnTheGo();
    TEST_ASSERT_EQUAL(0, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
}

/* A song keeps its id when others come and go. */
static void test_song_ids(void) {
    make_library();
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    uint32_t ids[8];
    char titles[8][TRACK_TEXT_SIZE];
    for (size_t i = 0; i < 8; ++i) {
        MusicLibraryTrack track;
        TEST_ASSERT_TRUE(MusicCatalog_GetTrack(i, &track));
        strcpy(titles[i], track.title);
        ids[i] = MusicCatalog_SongId(i);
        for (size_t j = 0; j < i; ++j) TEST_ASSERT_TRUE(ids[i] != ids[j]);
    }
    song(ROOT "/new.mp3", "Aaa", "Aaa", "Aaa", NULL, "1");
    TEST_ASSERT_EQUAL(0, remove(ROOT "/b/y.mp3"));
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    int found = 0;
    for (size_t i = 0; i < 8; ++i) {
        size_t now;
        MusicLibraryTrack track;
        if (!MusicCatalog_FindSong(ids[i], &now)) {
            TEST_ASSERT_EQUAL_STRING("Black Cow", titles[i]);
            continue;
        }
        TEST_ASSERT_TRUE(MusicCatalog_GetTrack(now, &track));
        TEST_ASSERT_EQUAL_STRING(titles[i], track.title);
        found++;
    }
    TEST_ASSERT_EQUAL(7, found);
}

static void test_albums_by_cover(void) {
    make_library();
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    MusicList covers = MusicCatalog_List(MUSIC_LIST_COVERS);
    ASSERT_ROWS(covers, "Abbey Road", "Help!", "Aja", "Untitled Folder", "Hits");
    size_t last = 0;
    for (size_t i = 0; i < 8; ++i) {
        size_t album = MusicCatalog_Album(i);
        TEST_ASSERT_TRUE(album == last || album == last + 1u);
        last = album;
        TEST_ASSERT_TRUE(MusicList_Track(&covers, album) <= i);
    }
    TEST_ASSERT_EQUAL(4, last);
    ASSERT_ROWS(MusicList_Open(&covers, 2), "Black Cow", "Aja");
}

static void test_sorting_and_letters(void) {
    song(ROOT "/1.mp3", "Zebra", "Émilie Simon", "Z", NULL, "1");
    song(ROOT "/2.mp3", "Éclair", "Eels", "The Y", NULL, "1");
    song(ROOT "/3.mp3", "Echo", "The Doors", "X", NULL, "1");
    song(ROOT "/4.mp3", "99 Luftballons", "Nena", "99", NULL, "1");
    TEST_ASSERT_TRUE(MusicCatalog_Scan(ROOT, NULL, NULL));
    MusicList songs = MusicCatalog_List(MUSIC_LIST_SONGS);
    TEST_ASSERT_EQUAL('#', MusicList_Letter(&songs, 0));
    TEST_ASSERT_EQUAL('E', MusicList_Letter(&songs, 1));
    TEST_ASSERT_EQUAL('Z', MusicList_Letter(&songs, 3));
    TEST_ASSERT_EQUAL(0, MusicList_Letter(&songs, 4));
    MusicList artists = MusicCatalog_List(MUSIC_LIST_ARTISTS);
    TEST_ASSERT_EQUAL_STRING("The Doors", MusicList_Text(&artists, 0));
    TEST_ASSERT_EQUAL('D', MusicList_Letter(&artists, 0));
    MusicList tracks = MusicCatalog_List(MUSIC_LIST_TRACKS);
    TEST_ASSERT_EQUAL(0, MusicList_Letter(&tracks, 0));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_id3_versions);
    RUN_TEST(test_text_is_reduced_to_what_the_font_has);
    RUN_TEST(test_letters_with_accents);
    RUN_TEST(test_accents_written_separately);
    RUN_TEST(test_cover_art_before_the_title);
    RUN_TEST(test_itunes_frame_sizes);
    RUN_TEST(test_unsynchronised_tag);
    RUN_TEST(test_id3v1);
    RUN_TEST(test_variable_bitrate_length_comes_from_the_header);
    RUN_TEST(test_flac_comments);
    RUN_TEST(test_damaged_tags);
    RUN_TEST(test_lists);
    RUN_TEST(test_an_unchanged_card_is_not_read_again);
    RUN_TEST(test_scan_can_be_stopped);
    RUN_TEST(test_more_music_than_fits);
    RUN_TEST(test_empty_and_missing_folders);
    RUN_TEST(test_sample_music);
    RUN_TEST(test_cache_distinguishes_folder_and_file);
    RUN_TEST(test_artist_sorting_keeps_distinct_names);
    RUN_TEST(test_playlists);
    RUN_TEST(test_on_the_go_list);
    RUN_TEST(test_song_ids);
    RUN_TEST(test_albums_by_cover);
    RUN_TEST(test_sorting_and_letters);
    return UNITY_END();
}
