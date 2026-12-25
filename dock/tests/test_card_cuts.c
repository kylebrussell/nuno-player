/* A copy to a real FAT32 or exFAT volume that is cut short at any write. A file system changes a name
 * in several steps, and the simulator's card, on which test_ripper cuts, does it in one. */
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
static const char *const ONE[] = { "One", "Two" }, *const ELSE[] = { "This", "That" };
/* With names as long as these, a name takes up more than one sector of its folder. */
static const char *const LONG[] = { "A Song With a Title So Long That Nobody Who Asks for It at a Concert Ever Got to the End of It Before the Next One",
                                    "Another Song" };
static const char LONG_ALBUM[] = "An Album With a Title So Long That the Sleeve Needed a Second Sleeve Around It Just to Have Room for the Whole of the Name";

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

static RipResult rip(bool again) {
    static CardDrive card;
    RipHost host = { .drive = &s_mmc, .now_ms = now_ms, .report = report };
    RipSettings settings;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &host.files));
    RipSettings_Default(&settings);
    s_read_to_fail = s_fail_read;
    RipResult result = Ripper_Run(&s_ripper, &host, &settings, s_seen, again);
    (void)FatFiles_Unmount();
    return result;
}

/* --- Where to cut ----------------------------------------------------- */

/* Every write, and how many there were since the card last had to save everything. Moving and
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
static unsigned s_songs[SONGS], s_strange, s_albums, s_hidden, s_shared, s_freed, s_lost, s_clusters;

static uint32_t fat_entry(const FATFS *fs, DWORD cluster) {
    const uint8_t *entry = s_image + fs->fatbase * 512u + cluster * 4u;
    return (uint32_t)entry[0] | (uint32_t)entry[1] << 8 | (uint32_t)entry[2] << 16 | (uint32_t)entry[3] << 24;
}

static bool is_used(const FATFS *fs, DWORD cluster) {
    if (fs->fs_type != FS_EXFAT) return fat_entry(fs, cluster) != 0u;
    return s_image[fs->bitbase * 512u + (cluster - 2u) / 8u] >> ((cluster - 2u) % 8u) & 1u;
}

/* The space of a file or folder has to be marked as used, and nobody else may have it. */
static void claim(const FFOBJID *obj, FSIZE_t bytes, bool to_the_end) {
    const FATFS *fs = obj->fs;
    const FSIZE_t size = (FSIZE_t)fs->csize * 512u;
    DWORD cluster = obj->sclust;
    for (FSIZE_t left = bytes; cluster && (to_the_end || left > 0u); left -= left < size ? left : size) {
        s_clusters++;
        s_shared += s_owned[cluster]++ > 0u;
        if (!is_used(fs, cluster)) {
            s_freed++;
            return;
        }
        bool in_a_row = fs->fs_type == FS_EXFAT && obj->stat == 2u; /* without a chain */
        cluster = in_a_row ? cluster + 1u : fat_entry(fs, cluster) & 0x0FFFFFFFu;
        if (cluster < 2u || cluster >= fs->n_fatent) {
            s_freed += !to_the_end && left > size;
            return;
        }
    }
}

static unsigned used_clusters(const FATFS *fs) {
    unsigned used = 0;
    for (DWORD cluster = 2; cluster < fs->n_fatent; cluster++) used += is_used(fs, cluster);
    return used;
}

/* On FAT, a folder has the start of the one that it is in. A computer's disk check looks at that. */
static bool knows_its_parent(const FFOBJID *obj, DWORD parent) {
    const FATFS *fs = obj->fs;
    const uint8_t *dots = s_image + (fs->database + (LBA_t)(obj->sclust - 2u) * fs->csize) * 512u + 32u;
    return dots[0] == '.' && dots[1] == '.' && ((DWORD)dots[26] | (DWORD)dots[27] << 8 | (DWORD)dots[20] << 16 | (DWORD)dots[21] << 24) == parent;
}

static void look_into(char path[ROOM], DWORD parent) {
    DIR folder;
    FILINFO info;
    size_t length = strlen(path);
    unsigned songs = 0;
    TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_opendir(&folder, path), path);
    const DWORD here = folder.obj.sclust;
    s_lost += here && folder.obj.fs->fs_type != FS_EXFAT && !knows_its_parent(&folder.obj, parent);
    if (!folder.obj.sclust) folder.obj.sclust = (DWORD)folder.obj.fs->dirbase; /* the root */
    claim(&folder.obj, folder.obj.objsize, folder.obj.fs->fs_type != FS_EXFAT || !path[0]);
    if (!path[0]) folder.obj.sclust = 0;
    s_hidden += strncmp(path, COPY_FOLDER "/", sizeof(COPY_FOLDER)) == 0;
    while (f_readdir(&folder, &info) == FR_OK && info.fname[0]) {
        static Listener l;
        snprintf(path + length, ROOM - length, "/%s", info.fname);
        if (info.fattrib & AM_DIR) {
            look_into(path, here);
        } else {
            TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_open(&l.fil, path, FA_READ), path);
            claim(&l.fil.obj, f_size(&l.fil), false);
            unsigned song = (unsigned)atoi(info.fname) - 1u;
            if (strncmp(path, "/Music/", 7u) == 0 && strncmp(path, "/Music/Someone/Other", 20u) != 0 && strstr(info.fname, ".flac")) {
                TEST_ASSERT_LESS_THAN_MESSAGE(SONGS, song, path);
                songs++;
                l.at = 0u, l.want = s_pcm + START[song] * 2352u, l.same = true;
                FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
                FLAC__stream_decoder_init_stream(d, read_flac, NULL, NULL, NULL, NULL, heard, NULL, damaged, &l);
                FLAC__stream_decoder_process_until_end_of_stream(d);
                FLAC__stream_decoder_delete(d);
                bool whole = l.same && l.at == (START[song + 1u] - START[song]) * 2352u;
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

static uint32_t s_wasted, s_system; /* bytes in clusters that belong to nothing: the most so far, and on an empty card */

/* Each album has every song once. */
static void check_card(const char *when, unsigned songs, unsigned albums) {
    static CardDrive card;
    DockFiles files;
    FATFS *fs;
    DWORD free_clusters;
    char path[ROOM] = "";
    memset(s_owned, 0, sizeof(s_owned));
    memset(s_songs, 0, sizeof(s_songs));
    s_strange = s_albums = s_shared = s_freed = s_lost = s_hidden = s_clusters = 0;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&card, &files));
    look_into(path, 0);
    TEST_ASSERT_EQUAL(FR_OK, f_getfree("", &free_clusters, &fs));
    uint32_t wasted = (used_clusters(fs) - s_clusters) * fs->csize * 512u - s_system;
    TEST_ASSERT_TRUE(FatFiles_Unmount());
    TEST_ASSERT_EQUAL_MESSAGE(0, s_strange, when);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_freed, when);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_shared, when);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_lost, when);
    for (unsigned i = 0; i < SONGS; i++) TEST_ASSERT_EQUAL_MESSAGE(songs >> i & 1u ? albums : 0u, s_songs[i], when);
    TEST_ASSERT_EQUAL_MESSAGE(albums, s_albums, when);
    s_wasted = wasted > s_wasted ? wasted : s_wasted;
}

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
    TEST_ASSERT_NULL_MESSAGE(strstr(log, "\nmissing"), when);
}

/* --- Situations -------------------------------------------------------- */

static void plug_in(void) {
    SimUsb_Init(&s_cd), SimUsb_Init(&s_player);
    s_cd.cd = &s_drive;
    s_player.image = s_image, s_player.sectors = CARD;
    s_bulk = s_player.bot.bulk;
    s_player.bot.bulk = bulk;
    CdDrive_Init(&s_mmc, &s_cd.bot);
}

static void empty_card(void) {
    static uint8_t work[65536];
    static CardDrive card;
    MKFS_PARM how = { .fmt = s_type, .au_size = s_type == FM_FAT32 ? 512u : 0u };
    plug_in();
    memset(s_image, 0, CARD * 512u);
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&card, &s_player.bot));
    FatFiles_Use(&card);
    TEST_ASSERT_EQUAL(FR_OK, f_mkfs("", &how, work, sizeof(work)));
    TEST_ASSERT_TRUE(FatFiles_Unmount());
    s_wasted = s_system = 0;
    check_card("empty card", 0, 0);
    s_system = s_wasted, s_wasted = 0;
}

static void scratch(uint32_t sectors) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = sectors, .unreadable = true };
}

typedef enum { FIRST_COPY, SAME_NAMES, NEW_NAMES, LATE_SONG, WAITED } Situation;
static Situation s_situation;

static void disc_goes_in(void) {
    bool other_names = s_situation == NEW_NAMES;
    put_in(START, other_names ? LONG_ALBUM : "Test Disc", other_names ? LONG : ONE);
}

/* What was there before the copy that gets cut. True if the button is held for that one. */
static bool prepare(Situation situation) {
    empty_card();
    s_situation = situation;
    if (situation != FIRST_COPY) {
        put_in(START, "Test Disc", ONE);
        if (situation == LATE_SONG) scratch(START[1]);
        TEST_ASSERT_EQUAL(situation == LATE_SONG ? RIP_PARTLY : RIP_DONE, rip(false));
    }
    if (situation == WAITED) {
        scratch(START[1]);
        TEST_ASSERT_EQUAL(RIP_OLD_KEPT, rip(true));
    }
    TEST_ASSERT_EQUAL_MEMORY(s_before + USED * 512u, s_image + USED * 512u, (CARD - USED) * 512u);
    memcpy(s_before, s_image, USED * 512u);
    return situation == SAME_NAMES || situation == NEW_NAMES;
}

typedef enum { FINE, SCRATCHED, OTHER_DISC_FIRST, ONLY_A_HICCUP, CARD_ERRORS, CUT_AGAIN } Then;

static void finish_and_check(const char *when, Then then) {
    disc_goes_in();
    RipResult result = rip(false);
    TEST_ASSERT_TRUE_MESSAGE(result == RIP_DONE || result == RIP_ALREADY_THERE, when);
    check_card(when, 3, 1);
    TEST_ASSERT_EQUAL_MESSAGE(0, s_hidden, when);
    check_log(when);
    if (then == FINE) TEST_ASSERT_EQUAL_MESSAGE(RIP_ALREADY_THERE, rip(false), when);
}

/* What the cut left gets put in order by the next copy. One read fails in that, a different one each time. */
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
        finish_and_check(which, CARD_ERRORS);
        if (all) break;
    }
    return tries;
}

/* And the next copy is cut short as well, at each of its writes until it reads the disc again. */
static unsigned cut_again(const char *when) {
    static uint8_t cut[USED * 512u];
    unsigned tries = 0;
    memcpy(cut, s_image, sizeof(cut));
    for (uint32_t n = 1; n <= 60u; n++, tries++) {
        char which[120];
        memcpy(s_image, cut, sizeof(cut));
        plug_in();
        disc_goes_in();
        s_player.gone_after_writes = n;
        (void)rip(false);
        if (!s_player.gone) break;
        SimUsb_PlugIn(&s_player);
        s_player.gone_after_writes = 0;
        snprintf(which, sizeof(which), "%s, then %u", when, (unsigned)n);
        finish_and_check(which, CUT_AGAIN);
    }
    return tries;
}

static unsigned s_share, s_shares = 1u; /* of the cuts */

/* Copies, is cut short, and copies again, once for every write that matters. */
static void cut_everywhere(Situation situation, Then then) {
    unsigned cuts = 0, tries = 0, worthy = 0;
    bool held = prepare(situation);
    disc_goes_in();
    plug_in();
    s_writes = 0;
    s_listing = true;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(held));
    s_listing = false;
    check_card("without a cut", 3, 1);
    TEST_ASSERT_EQUAL(0, s_wasted);
    for (unsigned at = 0; at < s_writes; at++) {
        char when[80];
        if (!worth_a_cut(at) || worthy++ % s_shares != s_share) continue;
        memcpy(s_image, s_before, USED * 512u);
        disc_goes_in();
        plug_in();
        snprintf(when, sizeof(when), "write %u of %u", at + 1u, s_writes);
        if (then == ONLY_A_HICCUP) {
            s_trouble_at = s_write[at].sectors;
        } else {
            s_player.gone_after_writes = s_write[at].sectors;
        }
        (void)rip(held);
        if (then == ONLY_A_HICCUP) {
            s_trouble_at = 0;
            s_player.fail_writes = 0;
        } else {
            TEST_ASSERT_TRUE_MESSAGE(s_player.gone, when);
            SimUsb_PlugIn(&s_player);
            s_player.gone_after_writes = 0;
        }
        cuts++;
        if (then == OTHER_DISC_FIRST) {
            put_in(OTHER, "Other", ELSE);
            TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, rip(false), when);
        }
        if (then == SCRATCHED) { /* so whatever has got lost stays lost */
            disc_goes_in();
            scratch(DISC);
            RipResult result = rip(false);
            TEST_ASSERT_TRUE_MESSAGE(result != RIP_CARD_FAILED && result != RIP_CARD_FULL, when);
            if (situation != FIRST_COPY) {
                bool late = situation == LATE_SONG && result != RIP_DONE && result != RIP_ALREADY_THERE;
                check_card(when, late ? 2u : 3u, 1);
            }
        }
        if (then == CARD_ERRORS) tries += fail_every_read(when);
        else if (then == CUT_AGAIN) tries += cut_again(when);
        else finish_and_check(when, then);
    }
    printf("%u cuts, %u writes, %u more failures, at most %u bytes wasted\n", cuts, s_writes, tries, (unsigned)s_wasted);
    TEST_ASSERT_GREATER_THAN(50, worthy);
    /* What was being written or removed is marked as used and has no name any more. That is one
     * song for each cut, and a computer's disk check gives it back. */
    TEST_ASSERT_LESS_OR_EQUAL((then == CUT_AGAIN ? 2u : 1u) * (START[1] - START[0]) * 2352u, s_wasted);
    TEST_ASSERT_EQUAL_MEMORY(s_before + USED * 512u, s_image + USED * 512u, (CARD - USED) * 512u);
}

static Then s_then;
static void test_a_first_copy(void) { cut_everywhere(FIRST_COPY, s_then); }
static void test_a_fresh_copy(void) { cut_everywhere(SAME_NAMES, s_then); }
static void test_a_fresh_copy_with_long_names(void) { cut_everywhere(NEW_NAMES, s_then); }
static void test_a_late_song(void) { cut_everywhere(LATE_SONG, s_then); }
static void test_a_fresh_copy_that_waited_for_a_song(void) { cut_everywhere(WAITED, s_then); }

/* In parts, so that they can run side by side: test_card_cuts fat32|exfat situation then [share/shares].
 * The share is of the cuts: 0/8 is the first of eight. Without it, all of them. */
int main(int count, char **arguments) {
    static const char *const then[] = { "fine", "scratched", "other_disc", "hiccup", "card_errors", "cut_again" };
    setvbuf(stdout, NULL, _IONBF, 0);
    if (count < 4 || count > 5) return 2;
    if (count == 5 && (sscanf(arguments[4], "%u/%u", &s_share, &s_shares) != 2 || s_share >= s_shares)) return 2;
    s_type = strcmp(arguments[1], "exfat") == 0 ? FM_EXFAT : FM_FAT32;
    while (strcmp(then[s_then], arguments[3]) != 0) {
        if (++s_then > CUT_AGAIN) return 2;
    }
    s_pcm = make_pcm(DISC);
    s_image = calloc(CARD, 512u);
    s_before = calloc(CARD, 512u);
    s_seen = malloc(READER_WINDOW * 4u);
    UNITY_BEGIN();
    if (strcmp(arguments[2], "first") == 0) RUN_TEST(test_a_first_copy);
    if (strcmp(arguments[2], "same") == 0) RUN_TEST(test_a_fresh_copy);
    if (strcmp(arguments[2], "long") == 0) RUN_TEST(test_a_fresh_copy_with_long_names);
    if (strcmp(arguments[2], "late") == 0) RUN_TEST(test_a_late_song);
    if (strcmp(arguments[2], "waited") == 0) RUN_TEST(test_a_fresh_copy_that_waited_for_a_song);
    int failed = UNITY_END();
    return Unity.NumberOfTests == 1u ? failed : 2;
}
