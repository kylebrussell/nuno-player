/* A copy to a real FAT32 or exFAT volume that is cut short. FAT replaces a file in several steps,
 * and the simulator's card, on which test_ripper cuts, does it in one. */
#include "fat_files.h"
#include "ripper.h"
#include "sim_usb.h"
#include "test_disc_pcm.h"

#include "unity.h"

#include "ff.h"

#include "FLAC/stream_decoder.h"

#include <stdio.h>
#include <stdlib.h>

#define SONGS 2u
#define DISC  300u
#define CARD  (36u * 2048u) /* sectors: 36 MB is about the least that FAT32 can have */
#define USED  (8u * 2048u) /* none of this gets any further */
#define ROOM  400u
#define READS 40u

static const uint32_t START[] = { 0, 150, DISC }, OTHER[] = { 0, 130, DISC };
static const char *const ONE[] = { "One", "Two" }, *const UNO[] = { "Uno", "Dos" }, *const ELSE[] = { "This", "That" };

static uint8_t *s_pcm, *s_image, *s_before;
static uint32_t *s_seen;
static BYTE s_type;
static SimDrive s_drive;
static SimUsb s_cd, s_player;
static MmcDrive s_mmc;
static Ripper s_ripper;
static uint8_t s_text[2048];

void setUp(void) {}
void tearDown(void) {}

/* --- The copy --------------------------------------------------------- */

static void put_in(const uint32_t *start, const char *album, const char *const *titles) {
    load_disc(&s_drive, s_pcm, start, SONGS);
    s_drive.cd_text = s_text;
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), album, "Someone", titles, NULL, SONGS);
}

static uint32_t now_ms(void *context) { (void)context; return (uint32_t)(s_drive.busy_us / 1000u); }
static bool report(void *context, const RipStatus *status) { (void)context, (void)status; return true; }

static unsigned s_read_to_fail, s_fail_read; /* counted from when the card has been mounted; 0 = none */

static bool (*s_rename)(void *context, const char *from, const char *to, bool replace);
static bool cut_before_final_log(void *context, const char *from, const char *to, bool replace) {
    if (s_ripper.status.stage == RIP_STAGE_FINISHING && !strcmp(from, LOG_FOLDER "/new.tmp")) {
        s_player.gone = true;
        return false;
    }
    return s_rename(context, from, to, replace);
}

static RipResult rip_until(bool again, bool cut_final_log) {
    static CardDrive card;
    RipHost host = { .drive = &s_mmc, .now_ms = now_ms, .report = report };
    RipSettings settings;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &host.files));
    if (cut_final_log) {
        s_rename = host.files.rename;
        host.files.rename = cut_before_final_log;
    }
    RipSettings_Default(&settings);
    s_read_to_fail = s_fail_read;
    RipResult result = Ripper_Run(&s_ripper, &host, &settings, s_seen, again);
    (void)FatFiles_Unmount();
    return result;
}

static RipResult rip(bool again) { return rip_until(again, false); }

/* --- Where to cut ----------------------------------------------------- */

/* Every write, and how many there were since the card last had to save everything. Renaming and
 * removing do that every few writes, music does not. */
typedef struct { uint32_t sectors; unsigned flushes; } Write;
static Write s_write[20000];
static unsigned s_writes, s_trouble_at;
static bool s_listing;
static PipeResult (*s_bulk)(void *context, bool in, void *data, uint32_t size, uint32_t *moved, uint32_t timeout_ms);

static PipeResult bulk(void *context, bool in, void *data, uint32_t size, uint32_t *moved, uint32_t timeout_ms) {
    uint32_t before = s_player.written;
    if (s_read_to_fail && !in && size == 31u && ((const uint8_t *)data)[15] == 0x28u && --s_read_to_fail == 0u) {
        s_player.fail_reads = 3; /* each is tried three times */
    }
    PipeResult result = s_bulk(context, in, data, size, moved, timeout_ms);
    if (s_player.written != before) {
        if (s_listing) {
            TEST_ASSERT_LESS_THAN(sizeof(s_write) / sizeof(s_write[0]), s_writes);
            s_write[s_writes++] = (Write){ .sectors = s_player.written, .flushes = s_player.flushes };
        } else if (s_trouble_at && s_player.written >= s_trouble_at) {
            s_trouble_at = 0;
            s_player.fail_writes = 3; /* each is tried three times */
        }
    }
    return result;
}

static bool worth_a_cut(unsigned at) {
    unsigned first = at, last = at;
    while (first > 0u && s_write[first - 1u].flushes == s_write[at].flushes) first--;
    while (last + 1u < s_writes && s_write[last + 1u].flushes == s_write[at].flushes) last++;
    return last - first < 40u || at % 100u == 0u;
}

/* --- What is on the card ---------------------------------------------- */

typedef struct { FIL fil; size_t at; const uint8_t *want; bool same; } Listener;

static FLAC__StreamDecoderReadStatus read_flac(const FLAC__StreamDecoder *d, FLAC__byte out[], size_t *size, void *context) {
    (void)d;
    UINT got = 0;
    if (f_read(&((Listener *)context)->fil, out, (UINT)*size, &got) != FR_OK) return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
    *size = got;
    return got ? FLAC__STREAM_DECODER_READ_STATUS_CONTINUE : FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
}

static FLAC__StreamDecoderWriteStatus heard(const FLAC__StreamDecoder *d, const FLAC__Frame *frame, const FLAC__int32 *const in[], void *context) {
    (void)d;
    Listener *l = context;
    for (unsigned i = 0; i < frame->header.blocksize; i++, l->at += 4u) {
        const uint8_t *want = l->want + l->at;
        bool end = (size_t)(want - s_pcm) + 24u >= DISC * 2352u; /* the drive cannot reach the last six samples */
        l->same = l->same && (end || ((int16_t)(want[0] | want[1] << 8) == in[0][i] && (int16_t)(want[2] | want[3] << 8) == in[1][i]));
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void damaged(const FLAC__StreamDecoder *d, FLAC__StreamDecoderErrorStatus status, void *context) {
    (void)d, (void)status;
    ((Listener *)context)->same = false;
}

static uint8_t s_owned[CARD]; /* by cluster */
static unsigned s_songs[SONGS], s_strange, s_albums, s_shared, s_freed;

/* A file's space has to be marked as used, and nobody else may have it. */
static void claim(FIL *file) {
    const FATFS *fs = file->obj.fs;
    DWORD cluster = file->obj.sclust;
    for (FSIZE_t left = f_size(file), size = (FSIZE_t)fs->csize * 512u; left > 0u; left -= left < size ? left : size) {
        const uint8_t *entry = s_image + fs->fatbase * 512u + cluster * 4u;
        DWORD next = (DWORD)entry[0] | (DWORD)entry[1] << 8 | (DWORD)entry[2] << 16 | (DWORD)entry[3] << 24;
        bool used = next != 0u;
        if (fs->fs_type == FS_EXFAT) {
            used = s_image[fs->bitbase * 512u + (cluster - 2u) / 8u] >> ((cluster - 2u) % 8u) & 1u;
            if (file->obj.stat == 2u) next = cluster + 1u; /* all in a row, without a chain */
        }
        s_freed += !used;
        s_shared += s_owned[cluster]++ > 0u;
        if (!used) return;
        cluster = next & 0x0FFFFFFFu;
        if (left > size && (cluster < 2u || cluster >= fs->n_fatent)) {
            s_freed++;
            return;
        }
    }
}

static void look_into(char path[ROOM], const uint32_t *start) {
    DIR folder;
    FILINFO info;
    size_t length = strlen(path);
    unsigned songs = 0;
    TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_opendir(&folder, path), path);
    while (f_readdir(&folder, &info) == FR_OK && info.fname[0]) {
        static Listener l;
        snprintf(path + length, ROOM - length, "/%s", info.fname);
        if (info.fattrib & AM_DIR) {
            look_into(path, start);
        } else {
            TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_open(&l.fil, path, FA_READ), path);
            claim(&l.fil);
            unsigned song = (unsigned)atoi(info.fname) - 1u;
            if (strncmp(path, "/Music/Someone/Other", 20u) != 0 && strstr(info.fname, ".flac")) {
                TEST_ASSERT_LESS_THAN_MESSAGE(SONGS, song, path);
                songs++;
                l.at = 0u, l.want = s_pcm + start[song] * 2352u, l.same = true;
                FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
                FLAC__stream_decoder_init_stream(d, read_flac, NULL, NULL, NULL, NULL, heard, NULL, damaged, &l);
                FLAC__stream_decoder_process_until_end_of_stream(d);
                FLAC__stream_decoder_delete(d);
                bool whole = l.same && l.at == (start[song + 1u] - start[song]) * 2352u;
                s_songs[song] += whole;
                s_strange += !whole;
            }
            f_close(&l.fil);
        }
        path[length] = '\0';
    }
    f_closedir(&folder);
    s_albums += songs > 0u;
}

static void check_card(const char *when, unsigned albums) { /* each has every song once */
    static CardDrive card;
    DockFiles files;
    char path[ROOM] = "";
    memset(s_owned, 0, sizeof(s_owned));
    memset(s_songs, 0, sizeof(s_songs));
    s_strange = s_albums = s_shared = s_freed = 0;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &files));
    look_into(path, START);
    TEST_ASSERT_TRUE(FatFiles_Unmount());
    TEST_ASSERT_EQUAL_MESSAGE(0, s_strange, when);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_freed, when);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_shared, when);
    for (unsigned i = 0; i < SONGS; i++) TEST_ASSERT_EQUAL_MESSAGE(albums, s_songs[i], when);
    TEST_ASSERT_EQUAL_MESSAGE(albums, s_albums, when);
}

/* An album of ours that is all there, but not in the log, would stay without its names and covers. */
static void check_log(const char *when) {
    static CardDrive card;
    static FIL file;
    DockFiles files;
    char path[64], log[4096];
    UINT size = 0;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &files));
    snprintf(path, sizeof(path), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_open(&file, path, FA_READ), when);
    TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_read(&file, log, sizeof(log) - 1u, &size), when);
    f_close(&file);
    TEST_ASSERT_TRUE(FatFiles_Unmount());
    log[size] = '\0';
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(log, "\ncomplete\n"), when);
}

/* --- Tests ------------------------------------------------------------ */

static void plug_in(void) {
    SimUsb_Init(&s_cd), SimUsb_Init(&s_player);
    s_cd.cd = &s_drive;
    s_player.image = s_image, s_player.sectors = CARD;
    s_bulk = s_player.bot.bulk;
    s_player.bot.bulk = bulk;
    CdDrive_Init(&s_mmc, &s_cd.bot);
}

static void start_with(bool album) {
    static uint8_t work[65536];
    static CardDrive card;
    MKFS_PARM how = { .fmt = s_type, .au_size = s_type == FM_FAT32 ? 512u : 0u };
    put_in(START, "Test Disc", ONE);
    plug_in();
    memset(s_image, 0, CARD * 512u);
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    FatFiles_Use(&card);
    TEST_ASSERT_EQUAL(FR_OK, f_mkfs("", &how, work, sizeof(work)));
    TEST_ASSERT_TRUE(FatFiles_Unmount());
    if (album) TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    memcpy(s_before, s_image, CARD * 512u);
}

typedef enum {
    FINE, SCRATCHED, OTHER_DISC_FIRST, ONLY_A_HICCUP, KEEPS_A_SONG,
    UNREADABLE_FOR_A_MOMENT, THEIRS_COPIED_OVER, THEIRS_SAME_TITLES
} Then;

static void scratch(uint32_t sectors) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = sectors, .unreadable = true };
}

/* What the cut left under a temporary name, other than an empty file. */
static void look_for_leftovers(bool *has_song, bool *has_log) {
    static CardDrive card;
    DockFiles files;
    FILINFO song = {0}, log = {0};
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &files));
    *has_song = f_stat("/.nuno/rips/copying.tmp", &song) == FR_OK && song.fsize;
    *has_log = f_stat("/.nuno/rips/new.tmp", &log) == FR_OK && log.fsize;
    TEST_ASSERT_TRUE(FatFiles_Unmount());
}

/* The same album from another player, where its owner changed the names of the songs. */
static const char *const THEIRS[] = { "/Music/Someone/Test Disc/01 One.flac", "/Music/Someone/Test Disc/02 Two.flac" };
static uint8_t s_theirs[SONGS][1u << 20];
static UINT s_theirs_size[SONGS];

static void with_their_songs(void (*what)(FIL *file, unsigned song), BYTE mode, unsigned songs) {
    static CardDrive card;
    static FIL file;
    DockFiles files;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &files));
    if (mode & FA_WRITE) TEST_ASSERT_TRUE(Files_MakeWayFor(&files, THEIRS[0]));
    for (unsigned i = 0; i < songs; i++) {
        TEST_ASSERT_EQUAL(FR_OK, f_open(&file, THEIRS[i], mode));
        what(&file, i);
        TEST_ASSERT_EQUAL(FR_OK, f_close(&file));
    }
    TEST_ASSERT_TRUE(FatFiles_Unmount());
}

static void take(FIL *file, unsigned song) {
    TEST_ASSERT_EQUAL(FR_OK, f_read(file, s_theirs[song], sizeof(s_theirs[song]), &s_theirs_size[song]));
    TEST_ASSERT_LESS_THAN(sizeof(s_theirs[song]), s_theirs_size[song]);
}

static void take_and_retitle(FIL *file, unsigned song) {
    take(file, song);
    uint8_t *title = s_theirs[song];
    while (memcmp(title, "TITLE=", 6u) != 0) TEST_ASSERT_LESS_THAN(s_theirs[song] + 16384u, ++title);
    title[6] = 'X';
}

static void put(FIL *file, unsigned song) {
    UINT put = 0;
    TEST_ASSERT_EQUAL(FR_OK, f_write(file, s_theirs[song], s_theirs_size[song], &put));
    TEST_ASSERT_EQUAL(s_theirs_size[song], put);
}

static void compare(FIL *file, unsigned song) {
    static uint8_t now[sizeof(s_theirs[0])];
    UINT size = 0;
    TEST_ASSERT_EQUAL(FR_OK, f_read(file, now, sizeof(now), &size));
    TEST_ASSERT_EQUAL(s_theirs_size[song], size);
    TEST_ASSERT_EQUAL_MEMORY(s_theirs[song], now, size);
}

/* The next copy starts by putting the card in order. One read fails in that, a different one each time. */
static unsigned fail_every_read(const char *when) {
    static uint8_t cut[USED * 512u];
    unsigned tries = 0;
    memcpy(cut, s_image, sizeof(cut));
    for (unsigned n = 1; n <= READS; n++, tries++) {
        char which[120];
        memcpy(s_image, cut, sizeof(cut));
        s_fail_read = n;
        (void)rip(false);
        bool all = s_read_to_fail > 0u; /* it was done before it came to this one */
        s_fail_read = s_read_to_fail = 0;
        s_player.fail_reads = 0;
        snprintf(which, sizeof(which), "%s, read %u", when, n);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(RIP_CARD_FAILED, rip(false), which);
        check_card(which, 1);
        if (all) break;
    }
    return tries;
}

/* Copies, is cut short, and copies again, once for every write that matters. */
static void cut_everywhere(bool forced, const char *album, const char *const *titles, Then then) {
    unsigned cuts = 0, tries = 0, beside_theirs = 0;
    bool keeps = then == KEEPS_A_SONG, hiccup = then == ONLY_A_HICCUP;
    bool copied = then == THEIRS_COPIED_OVER || then == THEIRS_SAME_TITLES;
    if (copied) {
        start_with(true);
        with_their_songs(then == THEIRS_COPIED_OVER ? take_and_retitle : take, FA_READ, SONGS);
    }
    start_with(forced);
    put_in(START, album, titles);
    if (keeps) scratch(START[1]);
    plug_in();
    s_writes = 0;
    s_listing = true;
    TEST_ASSERT_EQUAL(keeps ? RIP_PARTLY : RIP_DONE, rip(forced));
    s_listing = false;
    for (unsigned at = 0; at < s_writes; at++) {
        char when[80];
        if (!worth_a_cut(at)) continue;
        memcpy(s_image, s_before, USED * 512u);
        put_in(START, album, titles);
        if (keeps) scratch(START[1]);
        plug_in();
        snprintf(when, sizeof(when), "write %u of %u", at + 1u, s_writes);
        if (hiccup) {
            s_trouble_at = s_write[at].sectors;
        } else {
            s_player.gone_after_writes = s_write[at].sectors;
        }
        RipResult result = rip(forced);
        if (hiccup) {
            s_trouble_at = 0;
            s_player.fail_writes = 0;
        } else {
            TEST_ASSERT_TRUE_MESSAGE(s_player.gone, when);
            SimUsb_PlugIn(&s_player);
        }
        if (then == OTHER_DISC_FIRST) {
            put_in(OTHER, "Other", ELSE);
            TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, rip(false), when);
        }
        put_in(START, album, titles);
        if (keeps) scratch(START[1]);
        else if (then == SCRATCHED || then == OTHER_DISC_FIRST) scratch(DISC);
        if (then == UNREADABLE_FOR_A_MOMENT) {
            bool has_song, has_log;
            look_for_leftovers(&has_song, &has_log);
            if (has_song) scratch(DISC); /* so that a song that gets lost stays lost */
            if (has_song || has_log) tries += fail_every_read(when); /* without its log, the album is copied twice */
            continue;
        }
        if (copied) with_their_songs(put, FA_WRITE | FA_CREATE_ALWAYS, SONGS);
        RipResult next = rip(false);
        TEST_ASSERT_NOT_EQUAL_MESSAGE(RIP_CARD_FAILED, next, when);
        if (copied) { /* that is all we need, unless somebody insists */
            if (then == THEIRS_COPIED_OVER) TEST_ASSERT_EQUAL_MESSAGE(RIP_ALREADY_THERE, next, when);
            bool has_song, has_log;
            look_for_leftovers(&has_song, &has_log);
            TEST_ASSERT_FALSE_MESSAGE(has_song || has_log, when);
            check_card(when, 1);
            with_their_songs(compare, FA_READ, SONGS); /* before the forced copy */
            next = rip(true);
            TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, next, when);
        }
        unsigned albums = 1;
        if (copied && strcmp(s_ripper.folder, "/Music/Someone/Test Disc") != 0) {
            with_their_songs(compare, FA_READ, SONGS);
            beside_theirs++;
            albums = 2;
        }
        if (then == FINE || (then == ONLY_A_HICCUP && result == RIP_CARD_FAILED)) {
            TEST_ASSERT_TRUE_MESSAGE(next == RIP_DONE || next == RIP_ALREADY_THERE, when);
            check_log(when);
        }
        check_card(when, albums);
        cuts++;
    }
    printf("%u cuts, %u writes, %u failed reads\n", cuts, s_writes, tries);
    TEST_ASSERT_GREATER_THAN(50, cuts + tries);
    if (copied) TEST_ASSERT_GREATER_THAN(cuts / 2u, beside_theirs); /* else we had it all already */
    TEST_ASSERT_EQUAL_MEMORY(s_before + USED * 512u, s_image + USED * 512u, (CARD - USED) * 512u);
}

static void test_a_first_copy(void) { cut_everywhere(false, "Test Disc", ONE, FINE); }
/* With names as long as these, the album's gain would begin in one sector of a song and end in the next
 * if it came after them. A cut between the two would leave half of each value. */
static void test_long_names(void) {
    static const char title[] = "A Song With a Title So Long That Nobody Who Asks for It at a Concert Ever Got to the End of It Before the Next %s";
    static const char album[] = "An Album With a Title So Long That the Sleeve Needed a Second Sleeve Around It Just to Have Room for the Whole of the Name";
    static char one[128], two[128];
    snprintf(one, sizeof(one), title, "1"), snprintf(two, sizeof(two), title, "2");
    cut_everywhere(false, album, (const char *const[]){ one, two }, FINE);
}
static void test_a_forced_copy_with_new_names(void) { cut_everywhere(true, "New Disc", UNO, FINE); }
/* The old songs are the only others there are, so none may go before its successor is safe. */
static void test_a_forced_copy_of_a_disc_that_is_then_scratched(void) { cut_everywhere(true, "Test Disc", ONE, SCRATCHED); }
static void test_another_disc_goes_in_first(void) { cut_everywhere(true, "Test Disc", ONE, OTHER_DISC_FIRST); }
static void test_a_card_that_refuses_a_few_writes(void) { cut_everywhere(true, "Test Disc", ONE, ONLY_A_HICCUP); }

static void test_a_kept_song_moves_to_the_new_album(void) { cut_everywhere(true, "New Disc", UNO, KEEPS_A_SONG); }
static void test_the_card_fails_while_it_is_put_in_order(void) {
    cut_everywhere(true, "Test Disc", ONE, UNREADABLE_FOR_A_MOMENT);
}

static void test_the_album_is_copied_over_from_another_player(void) { cut_everywhere(false, "Test Disc", ONE, THEIRS_COPIED_OVER); }

/* With unchanged titles, the only visible difference can be the album gain. */
static void test_another_players_copy_with_the_same_titles(void) { cut_everywhere(false, "Test Disc", ONE, THEIRS_SAME_TITLES); }

/* The last checkpoint has a missing song and no pending install. Supply only that song. */
static void test_one_song_added_before_the_final_log(void) {
    start_with(true);
    with_their_songs(take_and_retitle, FA_READ, 1);
    start_with(false);
    scratch(START[1]);
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip_until(false, true));
    TEST_ASSERT_TRUE(s_player.gone);
    SimUsb_PlugIn(&s_player);
    s_drive.scratches = 0;
    with_their_songs(put, FA_WRITE | FA_CREATE_NEW, 1);
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
    with_their_songs(compare, FA_READ, 1);
    check_card("missing song added before final log", 1);
}

int main(int count, char **arguments) {
    setvbuf(stdout, NULL, _IONBF, 0);
    s_type = count > 1 && strcmp(arguments[1], "exfat") == 0 ? FM_EXFAT : FM_FAT32;
    s_pcm = make_pcm(DISC);
    s_image = malloc(CARD * 512u);
    s_before = malloc(CARD * 512u);
    s_seen = malloc(READER_WINDOW * 4u);
    UNITY_BEGIN();
    RUN_TEST(test_a_first_copy);
    RUN_TEST(test_long_names);
    RUN_TEST(test_a_forced_copy_with_new_names);
    RUN_TEST(test_a_forced_copy_of_a_disc_that_is_then_scratched);
    RUN_TEST(test_another_disc_goes_in_first);
    RUN_TEST(test_a_card_that_refuses_a_few_writes);
    RUN_TEST(test_a_kept_song_moves_to_the_new_album);
    RUN_TEST(test_the_card_fails_while_it_is_put_in_order);
    RUN_TEST(test_the_album_is_copied_over_from_another_player);
    RUN_TEST(test_another_players_copy_with_the_same_titles);
    RUN_TEST(test_one_song_added_before_the_final_log);
    return UNITY_END();
}
