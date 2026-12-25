/* The dock as a whole: a CD drive and a player on its hub, and somebody's hands. */
#include "fat_files.h"
#include "posix_files.h"
#include "session.h"
#include "sim_usb.h"
#include "test_disc_pcm.h"
#include "unity.h"
#include "update.h"
#include "checksum.h"
#include "../firmware/cradle.h"

#include "ff.h"
#include "FLAC/stream_decoder.h"

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#define DISC 4000u
#define CARD (160u * 2048u) /* sectors: 160 MB */

static const uint32_t START[] = { 0, 1500, 1800, DISC };
static uint8_t *s_pcm, *s_image;
static uint32_t *s_seen;
static SimDrive s_drive;
static SimUsb s_cd, s_player;
static MmcDrive s_mmc;
static CardDrive s_card;
static DockHost s_host;
static DockSession s_dock;
static uint8_t s_text[2048];

static uint32_t s_ms;
static bool s_here, s_power, s_fast, s_weak, s_open;
static DockButton s_button;
static DockView s_view;
static unsigned s_cycles, s_restarts, s_updates;
static uint32_t s_powered_at, s_leave_at;
static uint16_t s_press_at; /* permille of a copy */
static uint32_t s_away_ms, s_back_at, s_bounced_at; /* how long the CD drive takes to come back */
static unsigned s_waking;   /* and how often it says "no disc" before it has found it */
static bool s_broken, s_silent_on_return, s_press_when_silent;
static uint32_t s_moods;    /* bit 1 << mood for each one it showed */

static uint32_t now_ms(void *c) { (void)c; return s_ms + (uint32_t)(s_drive.busy_us / 1000u); }
static void pause_ms(void *c, uint32_t ms) { (void)c; s_ms += ms; }
static DockButton button(void *c) {
    (void)c;
    if (s_press_when_silent && s_drive.timeouts > 0) s_button = BUTTON_PRESS, s_press_when_silent = false;
    DockButton b = s_button;
    s_button = BUTTON_NONE;
    return b;
}
static void show(void *c, const DockView *view) {
    (void)c;
    s_view = *view;
    s_moods |= 1u << view->mood;
    if (view->mood == MOOD_COPYING || view->mood == MOOD_REPAIRING) TEST_ASSERT_FALSE(s_fast);
    if (s_press_at && view->mood == MOOD_COPYING && view->permille >= s_press_at) s_button = BUTTON_PRESS, s_press_at = 0;
}
static MmcDrive *cd_drive(void *c) {
    if (s_back_at && now_ms(c) >= s_back_at && !s_broken) {
        s_back_at = 0;
        s_drive.gone = s_silent_on_return, s_drive.locked = false, s_drive.waking = s_waking;
        SimUsb_PlugIn(&s_cd);
    }
    return s_cd.gone ? NULL : &s_mmc;
}
static void restart_cd(void *c) {
    s_restarts++;
    s_drive.gone_after = 0;
    s_back_at = now_ms(c) + s_away_ms;
    (void)cd_drive(c);
}
static bool here(void *c) {
    if (s_leave_at && now_ms(c) >= s_leave_at) s_here = false, s_player.gone = true;
    return s_here && !(s_player.gone && s_power && !s_player.bounced);
}
static void power(void *c, bool on) {
    if (on && !s_power) SimUsb_PlugIn(&s_player), s_cycles++, s_powered_at = now_ms(c), s_open = false;
    s_power = on;
}
static void fast(void *c, bool on) { (void)c; s_fast = on; }
static CardDrive *card(void *c) {
    if (s_player.bounced) { /* it comes back by itself, but as if it were new */
        s_bounced_at = s_bounced_at ? s_bounced_at : now_ms(c);
        if (now_ms(c) - s_bounced_at < 1000u) return NULL;
        SimUsb_PlugIn(&s_player), s_bounced_at = 0, s_open = false;
    }
    if (!s_here || !s_power || now_ms(c) - s_powered_at < 1500u) return NULL; /* it takes a moment to appear */
    if (!s_open) s_open = CardDrive_Open(&s_card, &s_player.bot) == CARD_READY;
    return s_open ? &s_card : NULL;
}
static bool weak(void *c) { (void)c; return s_weak; }
static void update(void *c, const DockFiles *files) { (void)c; s_updates += (files->look(files->context, "/.nuno/dock.bin") == FILE_PRESENT); }

static void format(BYTE type) {
    static uint8_t work[65536];
    static CardDrive drive;
    MKFS_PARM how = { .fmt = type };
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
    FatFiles_Use(&drive);
    TEST_ASSERT_EQUAL(FR_OK, f_mkfs("", &how, work, sizeof(work)));
    TEST_ASSERT_TRUE(FatFiles_Unmount());
    s_player.written = 0;
}

void setUp(void) {
    static const char *const titles[] = { "One", "Two", "Three" };
    load_disc(&s_drive, s_pcm, START, 3);
    s_drive.cd_text = s_text;
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 3);
    s_drive.empty = true;
    SimUsb_Init(&s_cd), SimUsb_Init(&s_player);
    s_cd.cd = &s_drive;
    memset(s_image, 0, CARD * 512u);
    s_player.image = s_image, s_player.sectors = CARD;
    CdDrive_Init(&s_mmc, &s_cd.bot);
    format(FM_FAT32 | FM_FAT);
    s_ms = s_powered_at = s_leave_at = 0;
    s_here = s_power = s_fast = s_weak = s_open = false;
    s_button = BUTTON_NONE, s_press_at = 0;
    s_cycles = s_restarts = s_updates = 0;
    s_away_ms = s_back_at = s_bounced_at = s_waking = s_moods = 0;
    s_broken = s_silent_on_return = s_press_when_silent = false;
    s_host = (DockHost){ .now_ms = now_ms, .wait = pause_ms, .button = button, .show = show, .cd_drive = cd_drive,
                         .restart_cd_drive = restart_cd, .player_here = here, .player_power = power,
                         .player_fast_charge = fast, .card = card, .weak_power = weak, .update = update };
    Dock_Init(&s_dock, &s_host, s_seen);
}
void tearDown(void) {
    TEST_ASSERT_EQUAL(0, s_cd.protocol_errors);
    TEST_ASSERT_EQUAL(0, s_player.protocol_errors);
}

static void live(uint32_t ms) {
    for (uint32_t start = now_ms(NULL); now_ms(NULL) - start < ms;) Dock_Step(&s_dock);
}
static void put_disc_in(void) { live(1000), s_drive.open = s_drive.empty = false; }

/* --- Looking at the card afterwards --- */

typedef struct { FIL fil; size_t at; const uint8_t *want; bool same; } Listener;

static FLAC__StreamDecoderReadStatus read_flac(const FLAC__StreamDecoder *d, FLAC__byte out[], size_t *size, void *c) {
    (void)d;
    UINT got = 0;
    if (f_read(&((Listener *)c)->fil, out, (UINT)*size, &got) != FR_OK) return FLAC__STREAM_DECODER_READ_STATUS_ABORT;
    *size = got;
    return got ? FLAC__STREAM_DECODER_READ_STATUS_CONTINUE : FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
}
static FLAC__StreamDecoderWriteStatus heard(const FLAC__StreamDecoder *d, const FLAC__Frame *f, const FLAC__int32 *const in[], void *c) {
    (void)d;
    Listener *l = c;
    for (unsigned i = 0; i < f->header.blocksize; i++, l->at += 4) {
        const uint8_t *w = l->want + l->at;
        bool end = (size_t)(w - s_pcm) + 24u >= DISC * 2352u; /* the drive cannot reach the last six samples */
        l->same = l->same && (end || ((int16_t)(w[0] | w[1] << 8) == in[0][i] && (int16_t)(w[2] | w[3] << 8) == in[1][i]));
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}
static void oops(const FLAC__StreamDecoder *d, FLAC__StreamDecoderErrorStatus s, void *c) { (void)d, (void)s; ((Listener *)c)->same = false; }

static void check_card_in(const char *folder) {
    static const char *const names[] = { "01 One", "02 Two", "03 Three" };
    static Listener l;
    DockFiles files;
    CardDrive drive;
    SimUsb_PlugIn(&s_player);
    s_player.trouble_every = 0;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
    for (unsigned i = 0; i < 3; i++) {
        char path[128];
        snprintf(path, sizeof(path), "%s/%s.flac", folder, names[i]);
        TEST_ASSERT_EQUAL_MESSAGE(FR_OK, f_open(&l.fil, path, FA_READ), path);
        l.at = 0, l.want = s_pcm + START[i] * 2352u, l.same = true;
        FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
        FLAC__stream_decoder_init_stream(d, read_flac, NULL, NULL, NULL, NULL, heard, NULL, oops, &l);
        TEST_ASSERT_TRUE(FLAC__stream_decoder_process_until_end_of_stream(d));
        FLAC__stream_decoder_delete(d);
        f_close(&l.fil);
        TEST_ASSERT_TRUE_MESSAGE(l.same, path);
        TEST_ASSERT_EQUAL_size_t((START[i + 1] - START[i]) * 2352u, l.at);
    }
    TEST_ASSERT_TRUE(FatFiles_Unmount());
}
static void check_card(void) { check_card_in("/Music/Someone/Test Disc"); }

/* A fresh copy goes next to the old one, which then goes. */
static void check_fresh_copy(void) {
    CardDrive drive;
    DockFiles files;
    check_card_in("/Music/Someone/Test Disc (2)");
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
    TEST_ASSERT_EQUAL(FILE_MISSING, files.look(files.context, "/Music/Someone/Test Disc"));
    TEST_ASSERT_TRUE(FatFiles_Unmount());
}

/* --- Tests --- */

static void test_player_first_then_disc(void) {
    live(3000);
    TEST_ASSERT_EQUAL(MOOD_RESTING, s_view.mood);
    TEST_ASSERT_FALSE(s_power); /* no power on an empty plug */
    s_here = true;
    live(5000);
    TEST_ASSERT_TRUE(s_power && s_fast);
    TEST_ASSERT_TRUE(s_player.ejected); /* it can be used while it charges */
    TEST_ASSERT_EQUAL(1, s_cycles);
    put_disc_in();
    live(5000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    TEST_ASSERT_EQUAL(2, s_cycles);
    TEST_ASSERT_TRUE(s_drive.open);
    TEST_ASSERT_TRUE(s_player.ejected);
    TEST_ASSERT_TRUE(s_fast);
    TEST_ASSERT_GREATER_THAN(10, s_player.told);
    TEST_ASSERT_EQUAL(RIP_STAGE_FINISHING, s_player.stage_at_eject);
    TEST_ASSERT_EQUAL(RIP_STAGE_DONE, s_player.status.stage);
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_player.status.album);
    check_card();
}

static void test_disc_first_then_player(void) {
    put_disc_in();
    live(3000);
    TEST_ASSERT_EQUAL(MOOD_NEEDS_PLAYER, s_view.mood);
    s_here = true;
    live(8000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    TEST_ASSERT_EQUAL(1, s_cycles);
    check_card();
}

static void test_one_disc_after_another(void) {
    s_here = true;
    put_disc_in();
    live(8000);
    uint32_t written = s_player.written;
    put_disc_in(); /* the same one again */
    live(8000);
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, s_dock.result);
    TEST_ASSERT_EQUAL(RIP_STAGE_FINISHING, s_player.stage_at_eject);
    TEST_ASSERT_EQUAL(RIP_STAGE_ALREADY, s_player.status.stage);
    TEST_ASSERT_TRUE(s_drive.open);
    TEST_ASSERT_LESS_THAN(written + 200u, s_player.written);
    put_disc_in();
    live(600);
    s_button = BUTTON_HOLD; /* insists */
    live(20000);
    TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
    check_fresh_copy();
}

static void test_case_only_rerip_on_fat(void) {
    static const char *const upper[] = { "ONE", "TWO", "THREE" };
    for (unsigned exfat = 0; exfat <= 1; exfat++) {
        if (exfat) {
            tearDown();
            setUp();
            format(FM_EXFAT);
        }
        s_here = true;
        put_disc_in();
        live(8000);
        TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
        s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", upper, NULL, 3);
        put_disc_in();
        live(600);
        s_button = BUTTON_HOLD;
        live(20000);
        TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
        TEST_ASSERT_EQUAL_STRING("/Music/Someone/Test Disc (2)/02 TWO.flac", s_dock.ripper.copy.track[1].path);
        check_fresh_copy(); /* open each file under its original spelling and decode it */
    }
}

static void test_which_names_are_one_file(void) {
    const BYTE formats[] = { FM_FAT32, FM_EXFAT };
    for (unsigned i = 0; i < 2; i++) {
        static const char *const paths[] = { "/01 \xC3\x89t\xC3\xA9.flac", "/02 Two.flac" };
        CardDrive drive;
        DockFiles files;
        format(formats[i]);
        SimUsb_PlugIn(&s_player);
        TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
        TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
        for (unsigned k = 0; k < 2; k++) {
            DockFile *file = files.open(files.context, paths[k], true);
            TEST_ASSERT_TRUE(files.write(file, "same", 4));
            TEST_ASSERT_TRUE(files.close(file));
        }
        TEST_ASSERT_EQUAL(FILES_DISTINCT, files.compare(files.context, paths[0], paths[1]));
        TEST_ASSERT_EQUAL(FILES_SAME, files.compare(files.context, paths[1], paths[1]));
        TEST_ASSERT_EQUAL(FILES_SAME, files.compare(files.context, paths[1], "/02 TWO.flac"));
        TEST_ASSERT_EQUAL(FILES_SAME, files.compare(files.context, paths[0], "/01 \xC3\xA9T\xC3\x89.FLAC"));
        /* A different spelling of the same entry is not an interrupted rename. */
        TEST_ASSERT_EQUAL(MOVE_TAKEN, files.move(files.context, paths[1], "/02 TWO.flac"));
        TEST_ASSERT_EQUAL(FILE_PRESENT, files.look(files.context, paths[1]));
        TEST_ASSERT_EQUAL(FILES_UNKNOWN, files.compare(files.context, paths[0], "/03 Three.flac"));
        TEST_ASSERT_EQUAL(FILES_UNKNOWN, files.compare(files.context, "/03 Three.flac", paths[0]));

        /* The old album folder can be a regular file by the time cleanup resumes. */
        TEST_ASSERT_TRUE(files.make_folder(files.context, "/Music"));
        TEST_ASSERT_TRUE(files.make_folder(files.context, "/Music/Band"));
        const char *album = "/Music/Band/Album";
        DockFile *file = files.open(files.context, album, true);
        TEST_ASSERT_NOT_NULL(file);
        TEST_ASSERT_TRUE(files.write(file, "mine", 4));
        TEST_ASSERT_TRUE(files.close(file));
        files.remove_folder(files.context, album);
        files.remove_folder(files.context, "/Music/Band");
        TEST_ASSERT_TRUE(files.look(files.context, album) == FILE_PRESENT); /* also protects the nonempty parent */
        files.remove(files.context, album);
        files.remove_folder(files.context, "/Music/Band");
        TEST_ASSERT_FALSE(files.look(files.context, "/Music/Band") == FILE_PRESENT);
        TEST_ASSERT_TRUE(FatFiles_Unmount());
    }
}

static void write_file(DockFiles files, const char *path, const char *text) {
    DockFile *file = files.open(files.context, path, true);
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    TEST_ASSERT_TRUE(files.write(file, text, strlen(text)));
    TEST_ASSERT_TRUE(files.close(file));
}

static void check_file(DockFiles files, const char *path, const char *text) {
    char data[32] = "";
    size_t got = 0;
    DockFile *file = files.open(files.context, path, false);
    TEST_ASSERT_NOT_NULL_MESSAGE(file, path);
    TEST_ASSERT_TRUE(files.read(file, data, sizeof(data) - 1u, &got));
    TEST_ASSERT_TRUE(files.close(file));
    TEST_ASSERT_EQUAL_STRING(text, data);
}

/* The real card and the simulator's have to agree on all of this. */
static void check_moving(DockFiles files) {
    void *c = files.context;
    char name[16];
    TEST_ASSERT_EQUAL(FILE_MISSING, files.look(c, "/from"));
    TEST_ASSERT_EQUAL(FILE_MISSING, files.look(c, "/from/01.flac")); /* nor is its folder */
    TEST_ASSERT_EQUAL(FILE_MISSING, files.list(c, "/from", 0, name, sizeof(name)));
    TEST_ASSERT_TRUE(files.make_folder(c, "/from"));
    TEST_ASSERT_TRUE(files.make_folder(c, "/to"));
    TEST_ASSERT_EQUAL(FILE_MISSING, files.list(c, "/from", 0, name, sizeof(name)));
    write_file(files, "/from/01.flac", "one");
    write_file(files, "/from/02.flac", "two");
    TEST_ASSERT_EQUAL(FILE_PRESENT, files.list(c, "/from", 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("01.flac", name);
    TEST_ASSERT_EQUAL(FILE_PRESENT, files.list(c, "/from", 1, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("02.flac", name);
    TEST_ASSERT_EQUAL(FILE_MISSING, files.list(c, "/from", 2, name, sizeof(name)));
    TEST_ASSERT_EQUAL(FILE_UNKNOWN, files.list(c, "/from", 0, name, 4)); /* half a name is of no use */
    TEST_ASSERT_EQUAL(FILES_SAME, files.compare(c, "/from", "/from"));
    TEST_ASSERT_EQUAL(FILES_DISTINCT, files.compare(c, "/from", "/to"));
    TEST_ASSERT_EQUAL(FILES_UNKNOWN, files.compare(c, "/from", "/nowhere"));

    TEST_ASSERT_EQUAL(MOVE_GONE, files.move(c, "/nothing", "/to/nothing"));
    TEST_ASSERT_EQUAL(MOVE_FAILED, files.move(c, "/from", "/nowhere/album")); /* that folder has to be there */
    TEST_ASSERT_EQUAL(MOVE_DONE, files.move(c, "/from/01.flac", "/to/01.flac"));
    TEST_ASSERT_EQUAL(FILE_MISSING, files.look(c, "/from/01.flac"));
    check_file(files, "/to/01.flac", "one");
    write_file(files, "/from/01.flac", "mine");
    TEST_ASSERT_EQUAL(MOVE_TAKEN, files.move(c, "/from/01.flac", "/to/01.flac"));
    check_file(files, "/from/01.flac", "mine");
    check_file(files, "/to/01.flac", "one");
    TEST_ASSERT_EQUAL(MOVE_TAKEN, files.move(c, "/from", "/to"));
    TEST_ASSERT_EQUAL(MOVE_DONE, files.move(c, "/from", "/to/An Album With a Longer Name"));
    TEST_ASSERT_EQUAL(FILE_MISSING, files.look(c, "/from"));
    TEST_ASSERT_EQUAL(MOVE_DONE, files.move(c, "/from", "/to/An Album With a Longer Name")); /* before */
    check_file(files, "/to/An Album With a Longer Name/01.flac", "mine");
    check_file(files, "/to/An Album With a Longer Name/02.flac", "two");
    files.remove_folder(c, "/to/An Album With a Longer Name");
    TEST_ASSERT_EQUAL(FILE_PRESENT, files.look(c, "/to/An Album With a Longer Name")); /* it isn't empty */
    files.remove(c, "/to/An Album With a Longer Name/01.flac");
    files.remove(c, "/to/An Album With a Longer Name/02.flac");
    files.remove_folder(c, "/to/An Album With a Longer Name");
    files.remove(c, "/to/01.flac");
    files.remove_folder(c, "/to");
    TEST_ASSERT_EQUAL(FILE_MISSING, files.look(c, "/to"));
}

static void test_moving_in_the_simulator(void) {
    PosixCard card = { .root = "dock-moving-XXXXXX" };
    TEST_ASSERT_NOT_NULL(mkdtemp(card.root));
    check_moving(PosixFiles(&card));
    TEST_ASSERT_EQUAL(0, rmdir(card.root));
}

static void test_moving_on_a_card(void) {
    const BYTE formats[] = { FM_FAT32, FM_EXFAT };
    for (unsigned i = 0; i < 2; i++) {
        CardDrive drive;
        DockFiles files;
        format(formats[i]);
        TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
        TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
        check_moving(files);
        /* A card that doesn't answer proves nothing. */
        write_file(files, "/01.flac", "one");
        TEST_ASSERT_TRUE(FatFiles_Unmount());
        TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
        TEST_ASSERT_EQUAL(FILE_MISSING, files.look(files.context, "/02.flac"));
        TEST_ASSERT_TRUE(FatFiles_Unmount());
        for (unsigned what = 0; what < 4; what++) {
            char name[16];
            TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
            s_player.fail_reads = 3; /* all three attempts */
            if (what == 0) TEST_ASSERT_EQUAL(FILE_UNKNOWN, files.look(files.context, "/02.flac"));
            if (what == 1) TEST_ASSERT_EQUAL(FILE_UNKNOWN, files.list(files.context, "/", 0, name, sizeof(name)));
            if (what == 2) TEST_ASSERT_EQUAL(FILES_UNKNOWN, files.compare(files.context, "/01.flac", "/01.flac"));
            if (what == 3) TEST_ASSERT_EQUAL(MOVE_FAILED, files.move(files.context, "/01.flac", "/02.flac"));
            s_player.fail_reads = 0;
            TEST_ASSERT_TRUE(FatFiles_Unmount());
        }
        if (formats[i] == FM_EXFAT) { /* counting free clusters reads the allocation bitmap */
            uint64_t bytes;
            TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
            s_player.fail_reads = 3;
            TEST_ASSERT_FALSE(files.free_bytes(files.context, &bytes));
            TEST_ASSERT_TRUE(files.free_bytes(files.context, &bytes));
            TEST_ASSERT_GREATER_THAN_UINT64(0, bytes);
            TEST_ASSERT_TRUE(FatFiles_Unmount());
        }
    }
}

/* A file and a folder, cut short at each write. Moving again always gets there, with nothing lost. */
static void test_a_move_that_is_cut_short(void) {
    const BYTE formats[] = { FM_FAT32, FM_EXFAT };
    for (unsigned i = 0; i < 4; i++) {
        const char *from = i % 2u ? "/.nuno/album" : "/.nuno/album/01 A Long Song Name.flac";
        const char *to = i % 2u ? "/Music/Someone With a Long Name/An Album With a Longer Name" : "/Music/Someone With a Long Name/01 A Song.flac";
        const char *song = i % 2u ? "/Music/Someone With a Long Name/An Album With a Longer Name/01.flac" : to;
        unsigned both = 0, cuts = 0;
        for (unsigned cut = 1;; cut++) {
            CardDrive drive;
            DockFiles files;
            tearDown(), setUp();
            format(formats[i / 2u]);
            TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
            TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
            TEST_ASSERT_TRUE(Files_MakeWayFor(&files, "/.nuno/album/01.flac"));
            TEST_ASSERT_TRUE(Files_MakeWayFor(&files, to));
            if (i % 2u) {
                write_file(files, "/.nuno/album/01.flac", "one");
            } else {
                /* On FAT32, put the two long-name entries at the end of a sector and the
                 * short name at the start of the next. A cut must not leave it behind. */
                for (unsigned j = 0; j < 12; j++) {
                    char path[32];
                    snprintf(path, sizeof(path), "/.nuno/album/%u", j);
                    write_file(files, path, "other");
                }
                write_file(files, from, "one");
            }
            s_player.gone_after_writes = s_player.written + cut;
            (void)files.move(files.context, from, to);
            (void)FatFiles_Unmount();
            if (!s_player.gone) break;
            cuts++;
            SimUsb_PlugIn(&s_player);
            TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
            TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
            both += files.look(files.context, from) == FILE_PRESENT && files.look(files.context, to) == FILE_PRESENT;
            TEST_ASSERT_EQUAL(MOVE_DONE, files.move(files.context, from, to));
            TEST_ASSERT_EQUAL(FILE_MISSING, files.look(files.context, from));
            if (i % 2u == 0) {
                char name[64];
                TEST_ASSERT_EQUAL(FILE_MISSING, files.list(files.context, "/.nuno/album", 12, name, sizeof(name)));
            }
            check_file(files, song, "one");
            write_file(files, "/.nuno/other", "two"); /* and its space isn't free */
            check_file(files, song, "one");
            TEST_ASSERT_TRUE(FatFiles_Unmount());
        }
        TEST_ASSERT_GREATER_THAN(1, cuts);
        TEST_ASSERT_GREATER_THAN(0, both);
    }
}

static void test_taken_away_and_put_back(void) {
    s_here = true;
    put_disc_in();
    s_leave_at = 4500;
    live(10000);
    TEST_ASSERT_FALSE(s_power);
    TEST_ASSERT_EQUAL(MOOD_NEEDS_PLAYER, s_view.mood);
    s_leave_at = 0;
    s_here = true;
    live(15000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

static void test_cradle_power_during_blocked_read(void) {
    Cradle cradle = {0};
    /* The session cannot withdraw its request while it waits for the CD. */
    for (unsigned i = 0; i < 14; i++) Cradle_Sample(&cradle, 410u);
    TEST_ASSERT_FALSE(Cradle_Power(&cradle, true, false));
    Cradle_Sample(&cradle, 410u);
    TEST_ASSERT_TRUE(Cradle_Power(&cradle, true, false));
    TEST_ASSERT_FALSE(Cradle_Power(&cradle, false, false));
    TEST_ASSERT_FALSE(Cradle_Power(&cradle, true, true));
    Cradle_Sample(&cradle, 3300u);
    Cradle_Sample(&cradle, 3300u);
    TEST_ASSERT_TRUE(Cradle_Power(&cradle, true, false));
    Cradle_Sample(&cradle, 3300u);
    TEST_ASSERT_FALSE(Cradle_Power(&cradle, true, false));
}

static void test_taken_away_during_power_cycle(void) {
    s_here = true;
    live(3000);
    TEST_ASSERT_TRUE(s_dock.given_back);
    put_disc_in();
    s_leave_at = now_ms(NULL) + 600u; /* after the disc check, before power comes back */
    live(2000);
    TEST_ASSERT_EQUAL(1, s_cycles);
    TEST_ASSERT_FALSE(s_power);
    TEST_ASSERT_FALSE(s_fast);
    TEST_ASSERT_EQUAL(MOOD_NEEDS_PLAYER, s_view.mood);
}

static void test_charge_follows_supply(void) {
    Cradle cradle = {0};
    s_here = true;
    /* No high offer until the supply is confirmed, even at cold start. */
    for (unsigned i = 0; i < 4; i++) {
        s_weak = !atomic_load(&cradle.enough_power);
        live(500);
        TEST_ASSERT_FALSE(s_fast);
        Cradle_Supply(&cradle, true);
    }
    s_weak = !atomic_load(&cradle.enough_power);
    live(500);
    TEST_ASSERT_TRUE(s_fast);
    Cradle_Supply(&cradle, false);
    s_weak = !atomic_load(&cradle.enough_power);
    live(100);
    TEST_ASSERT_FALSE(s_fast);
    TEST_ASSERT_TRUE(s_view.weak_power);
    TEST_ASSERT_EQUAL(1, s_cycles);
}

static void test_drive_cannot_read_audio(void) {
    s_here = true;
    s_drive.refuse_audio = true;
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, s_dock.result);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
    TEST_ASSERT_FALSE(s_drive.open);
    TEST_ASSERT_TRUE(s_player.ejected);
    s_drive.refuse_audio = false;
    s_button = BUTTON_PRESS;
    live(1000);
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
    check_card();
}

static void test_final_flush_failed(void) {
    s_here = true;
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
    /* The same disc needs no writes, so its only flush is the last one. */
    put_disc_in();
    s_player.fail_flushes = 3;
    live(8000);
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, s_dock.result);
    TEST_ASSERT_EQUAL(RIP_STAGE_FINISHING, s_player.stage_at_eject);
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_TRUE(s_dock.given_back && s_player.ejected);
    TEST_ASSERT_FALSE(s_drive.open);
}

static void test_player_refuses_eject(void) {
    s_here = true;
    s_player.busy_ejects = 100;
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, s_dock.result);
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_FALSE(s_dock.given_back);
    TEST_ASSERT_FALSE(s_player.ejected);
    TEST_ASSERT_FALSE(s_drive.open);
    s_player.busy_ejects = 0;
    live(1000);
    TEST_ASSERT_TRUE(s_dock.given_back && s_player.ejected);
    TEST_ASSERT_FALSE(s_drive.open);
    s_button = BUTTON_HOLD;
    live(15000);
    TEST_ASSERT_EQUAL(RIP_STAGE_DONE, s_player.status.stage);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
}

static void test_the_button(void) {
    s_button = BUTTON_PRESS;
    live(200);
    TEST_ASSERT_TRUE(s_drive.open);
    s_here = true;
    put_disc_in();
    s_press_at = 500;
    live(8000);
    TEST_ASSERT_EQUAL(RIP_STOPPED, s_dock.result);
    TEST_ASSERT_TRUE(s_drive.open);
    TEST_ASSERT_FALSE(s_drive.locked);
    put_disc_in();
    live(10000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

static void test_bad_cables(void) {
    for (unsigned every = 7; every < 400; every = every * 3 + 1) {
        tearDown(), setUp();
        s_cd.trouble_every = every, s_player.trouble_every = every + 6;
        s_here = true;
        put_disc_in();
        live(20000);
        TEST_ASSERT_EQUAL_STRING("Done", RipResult_Text(s_dock.result));
        TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
        TEST_ASSERT_GREATER_THAN(1, s_cd.resets + s_player.resets);
        check_card();
    }
}

static void test_other_things_in_the_way(void) {
    /* A card that is not formatted. */
    memset(s_image, 0, 1u << 20);
    s_here = true;
    put_disc_in();
    live(5000);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL_STRING("Format the card as FAT32 or exFAT", s_player.status.message);
    TEST_ASSERT_TRUE(s_player.ejected);

    /* A player without a card, or asleep, is asked again now and then. */
    tearDown(), setUp();
    s_player.no_card = true;
    s_here = true;
    put_disc_in();
    live(70000);
    TEST_ASSERT_EQUAL(MOOD_LOADING, s_view.mood);
    TEST_ASSERT_EQUAL(3, s_cycles);
    s_player.no_card = false;
    live(40000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();

    /* An older player that does not know our command. */
    tearDown(), setUp();
    s_player.old_player = true;
    s_player.busy_ejects = 3;
    s_here = true;
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    TEST_ASSERT_TRUE(s_player.ejected);
    check_card();

    /* The CD drive drops out: it is restarted, and the copy goes on. */
    tearDown(), setUp();
    s_drive.gone_after = 3000;
    s_here = true;
    put_disc_in();
    live(20000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    TEST_ASSERT_EQUAL(1, s_restarts);
    TEST_ASSERT_EQUAL(0, s_player.stages >> RIP_STAGE_FAILED & 1u); /* so the player must not say it failed */
    check_card();

    /* But it is not restarted for ever, if it can't even say what is on the disc. */
    tearDown(), setUp();
    s_drive.silent_on = 0x43;
    s_here = true;
    put_disc_in();
    live(1000000);
    TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, s_dock.result);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL(3, s_restarts);

    /* A weak charger. */
    tearDown(), setUp();
    s_weak = s_here = true;
    live(4000);
    TEST_ASSERT_TRUE(s_power);
    TEST_ASSERT_FALSE(s_fast);
    TEST_ASSERT_TRUE(s_view.weak_power);
}

/* --- A drive that takes too long --- */

/* As in the dock: a drive that does not answer in time takes the player's connection along,
 * and it needs a while to start again and find its disc. */
static void slow_drive(uint32_t first, uint32_t count, uint32_t slow_ms) {
    s_cd.beside = &s_player;
    s_away_ms = 4000, s_waking = 9;
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = first, .count = count, .slow_ms = slow_ms };
}
#define MOODS(mood) (s_moods >> (mood) & 1u)
#define TOLD(stage_) (s_player.stages >> (stage_) & 1u)

static void test_a_slow_place_does_not_stop_the_copy(void) {
    for (unsigned forced = 0; forced < 2; forced++) {
        tearDown(), setUp();
        s_here = true;
        if (forced) {
            put_disc_in();
            live(8000);
            TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
        }
        slow_drive(1600, 40, 2000); /* 23 of them take longer than the dock waits */
        put_disc_in();
        live(600);
        s_button = forced ? BUTTON_HOLD : BUTTON_NONE;
        s_moods = 0, s_player.stages = 0;
        unsigned cycles = s_cycles;
        live(400000);
        TEST_ASSERT_EQUAL(1, s_drive.timeouts);
        TEST_ASSERT_EQUAL(1, s_restarts);
        TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result); /* and not "already there" */
        TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
        TEST_ASSERT_FALSE(MOODS(MOOD_FAILED)); /* nobody had to do anything, or was told to */
        TEST_ASSERT_FALSE(TOLD(RIP_STAGE_FAILED));
        TEST_ASSERT_LESS_OR_EQUAL(cycles + 1u, s_cycles); /* the player was not switched off for it */
        TEST_ASSERT_EQUAL(0, s_player.status.doubtful);
        TEST_ASSERT_TRUE(s_drive.open && s_player.ejected);
        if (forced) check_fresh_copy();
        else check_card();
    }
}

static void test_a_fresh_copy_waits_for_a_song_it_lacks(void) {
    static const char *const titles[] = { "One", "Two", "Three" };
    const BYTE formats[] = { FM_FAT32, FM_EXFAT };
    for (unsigned i = 0; i < 2; i++) {
        if (i) tearDown(), setUp();
        format(formats[i]);
        s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Before", "Someone", titles, NULL, 3);
        s_here = true;
        put_disc_in();
        live(8000);
        TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);

        s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 3);
        slow_drive(3500, 40, 2000); /* song three stalls after we gave up on song two */
        s_drive.scratch[1] = (Scratch){ .first = 1501, .count = 299, .unreadable = true };
        s_drive.scratches = 2;
        put_disc_in();
        live(600);
        s_button = BUTTON_HOLD;
        live(600000);
        TEST_ASSERT_EQUAL(1, s_restarts);
        TEST_ASSERT_EQUAL(RIP_OLD_KEPT, s_dock.result);
        TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
        TEST_ASSERT_EQUAL_STRING("Song 2 can't be read. Old copy kept.", s_player.status.message);
        TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
        TEST_ASSERT_TRUE(s_drive.open && s_player.ejected);
        check_card_in("/Music/Someone/Before");

        s_drive.scratches = 0; /* cleaned. Nobody has to hold the button again */
        uint32_t read = s_drive.sectors_read;
        put_disc_in();
        live(20000);
        TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
        TEST_ASSERT_LESS_THAN(1000, s_drive.sectors_read - read);
        check_card();
        CardDrive drive;
        DockFiles files;
        TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
        TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
        TEST_ASSERT_EQUAL(FILE_MISSING, files.look(files.context, "/Music/Someone/Before"));
        TEST_ASSERT_TRUE(FatFiles_Unmount());
    }
}

static void take_away_near_the_end(void *context, const DockView *view) {
    show(context, view);
    if (view->mood == MOOD_COPYING && view->permille >= 700u) s_here = false, s_player.gone = true;
}

/* Once the card knows that somebody insisted, taking the player away doesn't start it all over. */
static void test_a_fresh_copy_goes_on_when_the_player_is_back(void) {
    s_here = true;
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
    uint32_t read = s_drive.sectors_read;
    put_disc_in();
    live(600);
    s_button = BUTTON_HOLD;
    s_host.show = take_away_near_the_end;
    live(20000);
    s_host.show = show;
    TEST_ASSERT_EQUAL(MOOD_NEEDS_PLAYER, s_view.mood);
    TEST_ASSERT_FALSE(s_dock.again);
    s_here = true;
    live(20000);
    TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
    TEST_ASSERT_LESS_THAN(3u * START[3], s_drive.sectors_read - read); /* twice would be all of it, twice */
    check_fresh_copy();
}

static void slow_second_pass(void *context, const DockView *view) {
    show(context, view);
    if (view->mood == MOOD_COPYING && view->permille >= 900u && !s_drive.scratches) {
        slow_drive(3500, 40, 2000); /* already writing the third song */
    }
}

/* A good decode alone cannot tell us if a reset stranded the temporary
 * file's clusters. Compare actual free space to an uninterrupted copy. */
static void test_a_timeout_while_encoding_reclaims_the_partial_file(void) {
    const BYTE formats[] = { FM_FAT32, FM_EXFAT };
    for (unsigned fs = 0; fs < 2; fs++) {
        DWORD control = 0;
        for (unsigned timeout = 0; timeout < 2; timeout++) {
            tearDown(), setUp();
            format(formats[fs]);
            if (timeout) s_host.show = slow_second_pass;
            s_here = true;
            put_disc_in();
            live(500000);
            TEST_ASSERT_EQUAL(timeout, s_restarts);
            TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
            check_card();

            CardDrive drive;
            DockFiles files;
            FATFS *volume;
            DWORD reported, actual;
            TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&drive, &s_player.bot));
            TEST_ASSERT_TRUE(FatFiles_Mount(&drive, &files));
            char name[16]; /* nothing is left of the hidden copy */
            TEST_ASSERT_EQUAL(FILE_MISSING, files.list(files.context, COPY_FOLDER, 0, name, sizeof(name)));
            TEST_ASSERT_EQUAL(FR_OK, f_getfree("", &reported, &volume));
            volume->free_clst = 0xFFFFFFFFu; /* force a scan, bypass FAT32's FSInfo */
            TEST_ASSERT_EQUAL(FR_OK, f_getfree("", &actual, &volume));
            TEST_ASSERT_TRUE(FatFiles_Unmount());
            TEST_ASSERT_EQUAL_UINT32(actual, reported);
            if (!timeout) control = actual;
            TEST_ASSERT_EQUAL_UINT32(control, actual);
        }
    }
}

/* The player's half minute to show its card starts anew when a silent drive took it away.
 * Otherwise it would be switched off and on, just when it is about to come back. */
static void test_the_player_gets_its_time_after_a_silence(void) {
    s_here = true;
    slow_drive(1600, 40, 2000);
    s_away_ms = 0, s_waking = 0; /* the drive is back at once, the player is not */
    put_disc_in();
    live(400000);
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
    TEST_ASSERT_EQUAL(1, s_cycles);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

/* "No disc" alternates with "loading" for more than half a minute, with the
 * disc still inside. The drive must remember to read single sectors. */
static void test_slow_spinup(void) {
    s_here = true;
    slow_drive(1600, 40, 2000);
    s_waking = 65;
    put_disc_in();
    live(600000);
    TEST_ASSERT_EQUAL(1, s_restarts);
    TEST_ASSERT_EQUAL(RIP_DONE, s_dock.result);
    TEST_ASSERT_EQUAL(1, s_cycles);
    check_card();
}

/* If it takes longer than the whole minute, finding the disc at last
 * must not start the copy again without a button press. */
static void test_spinup_past_the_deadline(void) {
    s_here = true;
    slow_drive(1600, 40, 2000);
    s_waking = 135;
    put_disc_in();
    live(300000);
    TEST_ASSERT_EQUAL(1, s_restarts);
    TEST_ASSERT_EQUAL(DISC_READY, s_dock.disc);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
    TEST_ASSERT_TRUE(s_player.ejected);
}

/* A drive that hangs on GET EVENT still works with an empty tray and while
 * spinning up. Neither case needs to distinguish "open" from "empty". */
static void test_idle_drive_does_not_need_tray_events(void) {
    s_here = true;
    s_drive.silent_on = 0x4A;
    s_cd.beside = &s_player;
    s_away_ms = 4000, s_waking = 9;
    live(60000);
    TEST_ASSERT_EQUAL(0, s_restarts);
    put_disc_in();
    s_drive.waking = s_waking;
    live(30000);
    TEST_ASSERT_EQUAL(0, s_drive.timeouts);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

/* During recovery the tray does matter. A timeout of that question
 * resets both USB devices, so remember to skip it when they return. */
static void test_a_silent_tray_query_during_recovery(void) {
    s_here = true;
    slow_drive(1600, 40, 2000);
    s_drive.silent_on = 0x4A;
    put_disc_in();
    live(400000);
    TEST_ASSERT_EQUAL(2, s_restarts); /* the song, then GET EVENT */
    TEST_ASSERT_EQUAL(2, s_drive.timeouts);
    TEST_ASSERT_FALSE(TOLD(RIP_STAGE_FAILED));
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

/* A second press can come while the restarting drive still refuses
 * to eject. The first press should still open it once it is ready. */
static void test_a_second_press_while_waiting_to_eject(void) {
    s_here = true;
    slow_drive(1600, 40, 2000);
    s_press_when_silent = true;
    put_disc_in();
    while (s_dock.disc != DISC_LOADING && now_ms(NULL) < 100000) Dock_Step(&s_dock);
    TEST_ASSERT_TRUE(s_dock.open_tray);
    s_drive.locked = true;
    s_button = BUTTON_PRESS;
    Dock_Step(&s_dock);
    s_drive.locked = false;
    live(20000);
    TEST_ASSERT_EQUAL(RIP_STOPPED, s_dock.result);
    TEST_ASSERT_TRUE(s_drive.open);
    TEST_ASSERT_TRUE(s_player.ejected);
}

/* It never finds the disc again, and somebody puts in another one. That one is copied,
 * even if the drive takes an open tray for an empty one. */
static void test_the_next_disc_after_giving_up(void) {
    enum { TELLS, ANSWERS_WHEN_ASKED, CANNOT_TELL, STOPS_WHEN_ASKED };
    for (unsigned drive = TELLS; drive <= STOPS_WHEN_ASKED; drive++) {
        tearDown(), setUp();
        s_drive.vague = drive != TELLS;
        s_drive.no_events = drive == CANNOT_TELL;
        s_here = true;
        slow_drive(1600, 40, 2000);
        s_waking = 1000000;
        put_disc_in();
        live(200000);
        TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
        TEST_ASSERT_EQUAL_STRING("The CD drive stopped", s_player.status.message);
        if (drive == STOPS_WHEN_ASKED) {
            s_drive.silent_on = 0x4A;
            live(30000);
            TEST_ASSERT_EQUAL(2, s_restarts);
            TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
        }
        if (drive == CANNOT_TELL || drive == STOPS_WHEN_ASKED) {
            s_button = BUTTON_PRESS;
        } else {
            s_drive.open = true; /* with the button on the drive itself */
        }
        live(3000);
        TEST_ASSERT_TRUE(s_drive.open);
        TEST_ASSERT_EQUAL(MOOD_RESTING, s_view.mood);
        s_drive.scratches = 0;
        s_drive.waking = 9;
        s_drive.open = false;
        live(20000);
        TEST_ASSERT_EQUAL(drive == STOPS_WHEN_ASKED ? 2 : 1, s_restarts);
        TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
        TEST_ASSERT_EQUAL(RIP_STAGE_DONE, s_player.status.stage);
        check_card();
    }
}

/* The drive reconnects but never answers TEST UNIT READY. */
static void test_silent_while_finding_the_disc(void) {
    s_here = true;
    slow_drive(1600, 40, 2000);
    s_silent_on_return = true;
    put_disc_in();
    live(300000);
    TEST_ASSERT_EQUAL(4, s_restarts); /* one in the song and three outside */
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
    TEST_ASSERT_TRUE(s_player.ejected);
}

/* Two stops reading the table of contents and one trying to empty the
 * drive's cache. Only the latter is in the reader's list of silences. */
static void test_three_stops_outside_songs(void) {
    s_here = true;
    s_drive.silent_on = 0x43;
    slow_drive(DISC - READER_RAW_CHUNK - 1u, READER_CHUNK, 2000);
    put_disc_in();
    while (s_restarts < 2 && now_ms(NULL) < 100000) live(100);
    TEST_ASSERT_EQUAL(2, s_restarts);
    s_drive.silent_on = 0;
    live(300000);
    TEST_ASSERT_EQUAL(3, s_restarts);
    TEST_ASSERT_EQUAL(1, s_dock.silences.count);
    TEST_ASSERT_EQUAL_UINT32(READER_NO_TRACK, s_dock.silences.silence[0].track);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL_STRING("The CD drive stopped", s_player.status.message);
}

/* 14 stops in songs, then two reading the table of contents. */
static void test_a_disc_can_only_stop_the_drive_so_often(void) {
    s_here = true;
    s_drive.silent_on = 0x43;
    put_disc_in();
    s_dock.stops = s_dock.silences.count = READER_SILENCES - 2u;
    for (unsigned i = 0; i < s_dock.silences.count; i++) s_dock.silences.silence[i].track = START[i / READER_PATIENCE];
    live(300000);
    TEST_ASSERT_EQUAL(2, s_restarts);
    TEST_ASSERT_EQUAL(READER_SILENCES, s_dock.stops);
    TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, s_dock.result);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL_STRING("The CD drive stopped", s_player.status.message);
}

static void test_a_song_that_always_stops_the_drive(void) {
    s_here = true;
    slow_drive(1501, 299, 60000);
    put_disc_in();
    live(900000);
    TEST_ASSERT_EQUAL(READER_PATIENCE, s_drive.timeouts);
    TEST_ASSERT_EQUAL(READER_PATIENCE, s_restarts);
    TEST_ASSERT_EQUAL(RIP_PARTLY, s_dock.result);
    TEST_ASSERT_EQUAL(RIP_STAGE_DONE, s_player.status.stage);
    TEST_ASSERT_EQUAL(1, s_player.status.unread);
    TEST_ASSERT_EQUAL_STRING("Song 2 can't be read.", s_player.status.message);
    TEST_ASSERT_FALSE(TOLD(RIP_STAGE_FAILED));
    /* The disc is out, and the lights still say that something is missing. */
    TEST_ASSERT_TRUE(s_drive.open && s_player.ejected);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    /* Cleaned and put back in, it gets just that song. */
    s_drive.scratches = 0;
    uint32_t read = s_drive.sectors_read;
    put_disc_in();
    live(1000);
    TEST_ASSERT_NOT_EQUAL(MOOD_FAILED, s_view.mood);
    live(20000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    TEST_ASSERT_EQUAL(0, s_player.status.unread);
    TEST_ASSERT_LESS_THAN(1000, s_drive.sectors_read - read);
    check_card();
}

static void test_the_partly_sign_goes_with_the_player(void) {
    s_here = true;
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 1501, .count = 299, .unreadable = true };
    put_disc_in();
    live(300000);
    TEST_ASSERT_EQUAL(RIP_PARTLY, s_dock.result);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    s_here = false;
    live(2000);
    TEST_ASSERT_EQUAL(MOOD_RESTING, s_view.mood);
}

static void test_a_drive_that_does_not_come_back(void) {
    s_here = true;
    slow_drive(1600, 40, 60000);
    s_broken = true;
    put_disc_in();
    live(80000);
    TEST_ASSERT_EQUAL(MOOD_LOADING, s_view.mood); /* it is given a minute */
    TEST_ASSERT_EQUAL(RIP_STAGE_IDENTIFYING, s_player.status.stage);
    TEST_ASSERT_FALSE(s_player.ejected);
    live(60000);
    for (unsigned i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, s_dock.result);
        TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
        TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
        TEST_ASSERT_EQUAL_STRING("The CD drive stopped", s_player.status.message);
        TEST_ASSERT_TRUE(s_player.ejected); /* it can be used */
        TEST_ASSERT_EQUAL(1, s_restarts);
        live(300000);
    }
    /* Even if it does after all, the disc waits for somebody to say so. */
    s_broken = false;
    s_drive.scratches = 0;
    live(60000);
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    s_button = BUTTON_HOLD;
    live(60000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

static void test_a_drive_that_never_answers_a_read(void) {
    s_here = true;
    slow_drive(0, DISC, 60000);
    put_disc_in();
    live(3600000);
    TEST_ASSERT_LESS_OR_EQUAL(READER_SILENCES + 1u, s_restarts);
    uint32_t restarts = s_restarts;
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_player.status.stage);
    TEST_ASSERT_TRUE(s_player.ejected);
    live(600000);
    TEST_ASSERT_EQUAL(restarts, s_restarts); /* it has given up */
    TEST_ASSERT_EQUAL(MOOD_FAILED, s_view.mood);
}

static void test_the_button_when_the_drive_is_silent(void) {
    for (unsigned later = 0; later < 2; later++) {
        tearDown(), setUp();
        s_here = true;
        slow_drive(1600, 40, 60000);
        s_press_when_silent = !later;
        put_disc_in();
        if (later) { /* while it starts again */
            while (s_drive.timeouts == 0) live(100);
            live(1000);
            TEST_ASSERT_TRUE(s_dock.waiting);
            s_button = BUTTON_PRESS;
        }
        live(120000);
        TEST_ASSERT_EQUAL(1, s_drive.timeouts);
        TEST_ASSERT_EQUAL(RIP_STOPPED, s_dock.result);
        TEST_ASSERT_TRUE(s_drive.open);
        TEST_ASSERT_TRUE(s_player.ejected);
        TEST_ASSERT_EQUAL(MOOD_RESTING, s_view.mood);
        s_drive.scratches = 0;
        put_disc_in(); /* another day */
        live(20000);
        TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
        check_card();
    }
}

static void test_exfat(void) {
    format(FM_EXFAT);
    s_here = true;
    put_disc_in();
    live(8000);
    TEST_ASSERT_EQUAL(MOOD_DONE, s_view.mood);
    check_card();
}

/* --- New firmware on the card --- */

#define HALF 65536u
static uint8_t s_flash[2][HALF];
static uint32_t s_break_at; /* a write that goes wrong */
static bool erase_half(void *c, uint32_t size) { (void)c; memset(s_flash[1], 0xFF, (size + 8191u) / 8192u * 8192u); return true; }
static bool write_half(void *c, uint32_t at, const void *block) {
    (void)c;
    TEST_ASSERT_EQUAL(0, at % UPDATE_BLOCK);
    for (unsigned i = 0; i < UPDATE_BLOCK; i++) {
        TEST_ASSERT_EQUAL_HEX8(0xFF, s_flash[1][at + i]); /* only what is erased can be written */
        s_flash[1][at + i] = ((const uint8_t *)block)[i];
    }
    if (s_break_at && at == s_break_at) s_flash[1][at] ^= 1u;
    return true;
}
static void put_file(const DockFiles *files, const uint8_t *data, size_t size) {
    files->make_folder(files->context, "/.nuno");
    DockFile *f = files->open(files->context, UPDATE_PATH, true);
    TEST_ASSERT_TRUE(f && files->write(f, data, size) && files->close(f));
}
static bool there(const DockFiles *files, const char *path) { return (files->look(files->context, path) == FILE_PRESENT); }

static void test_interrupted_bad_update_rename(void) {
    DockFiles files;
    const UpdateFlash flash = { .capacity = HALF };
    format(FM_FAT32);
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&s_card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&s_card, &files));
    put_file(&files, (const uint8_t *)"bad", 3u);
    /* Fill the sector containing dock.bin, so its new name goes in the next one. */
    for (unsigned i = 0; i < 13; i++) {
        char path[24];
        snprintf(path, sizeof(path), "/.nuno/%u", i);
        write_file(files, path, "other");
    }
    s_player.gone_after_writes = s_player.written + 1u;
    (void)Update_Install(&files, &flash);
    (void)FatFiles_Unmount();
    SimUsb_PlugIn(&s_player);
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&s_card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&s_card, &files));
    TEST_ASSERT_EQUAL(FILES_SAME, files.compare(files.context, UPDATE_PATH, UPDATE_PATH ".bad"));
    uint64_t before, after;
    TEST_ASSERT_TRUE(files.free_bytes(files.context, &before));
    TEST_ASSERT_EQUAL(UPDATE_BAD_FILE, Update_Install(&files, &flash));
    TEST_ASSERT_FALSE(there(&files, UPDATE_PATH));
    check_file(files, UPDATE_PATH ".bad", "bad");
    TEST_ASSERT_TRUE(files.free_bytes(files.context, &after));
    TEST_ASSERT_EQUAL_UINT64(before, after); /* the remaining name still needs the data */
    TEST_ASSERT_TRUE(FatFiles_Unmount());
}

static void test_new_firmware(void) {
    static uint8_t file[40000 + 16];
    const UpdateFlash flash = { .running = s_flash[0], .spare = s_flash[1], .capacity = HALF, .erase = erase_half, .write = write_half };
    const uint32_t size = 40000u - 40000u % 128u, vectors[2] = { 0x20270000u, 0x08001235u };
    DockFiles files;
    TEST_ASSERT_EQUAL(CARD_READY, CardDrive_Open(&s_card, &s_player.bot));
    TEST_ASSERT_TRUE(FatFiles_Mount(&s_card, &files));
    memset(s_flash, 0x5A, sizeof(s_flash));
    TEST_ASSERT_EQUAL(UPDATE_NONE, Update_Install(&files, &flash));

    for (uint32_t i = 0; i < size; i++) file[i] = (uint8_t)(i * 7u + i / 256u);
    memcpy(file, vectors, sizeof(vectors));
    const uint32_t trailer[4] = { UPDATE_MAGIC, size, 1u, Crc32(0u, file, size) };
    memcpy(file + size, trailer, sizeof(trailer));

    put_file(&files, file, size + 16u); /* as it should be */
    TEST_ASSERT_EQUAL(UPDATE_INSTALLED, Update_Install(&files, &flash));
    TEST_ASSERT_EQUAL_MEMORY(file, s_flash[1], size);
    TEST_ASSERT_FALSE(there(&files, UPDATE_PATH));

    memcpy(s_flash[0], s_flash[1], HALF); /* now it runs; the same file once more */
    memset(s_flash[1], 0x5A, HALF);
    put_file(&files, file, size + 16u);
    TEST_ASSERT_EQUAL(UPDATE_SAME, Update_Install(&files, &flash));
    TEST_ASSERT_FALSE(there(&files, UPDATE_PATH));
    TEST_ASSERT_EQUAL_HEX8(0x5A, s_flash[1][0]);

    memset(s_flash[0], 0x5A, HALF);
    s_break_at = 1280u; /* the flash did not take it: keep the file, change nothing */
    put_file(&files, file, size + 16u);
    TEST_ASSERT_EQUAL(UPDATE_FAILED, Update_Install(&files, &flash));
    TEST_ASSERT_TRUE(there(&files, UPDATE_PATH));
    s_break_at = 0u;

    memset(s_flash[1], 0x5A, HALF); /* damaged, cut short, for something else, or no program: not even erased */
    /* _estack = 0x20270000 above was accepted. A stack outside contiguous
     * RAM must fail even if the checksum is valid. */
    const uint32_t bad_stacks[] = { 0x20000000u, 0x2026FFFFu, 0x20270004u, 0x20280000u, 0x28000000u };
    for (unsigned i = 0; i < sizeof(bad_stacks) / sizeof(bad_stacks[0]); i++) {
        memcpy(file, &bad_stacks[i], 4u);
        uint32_t sum = Crc32(0u, file, size);
        memcpy(file + size + 12u, &sum, 4u);
        put_file(&files, file, size + 16u);
        TEST_ASSERT_EQUAL(UPDATE_BAD_FILE, Update_Install(&files, &flash));
        TEST_ASSERT_EQUAL_HEX8(0x5A, s_flash[1][0]);
    }
    memcpy(file, vectors, sizeof(vectors));
    memcpy(file + size, trailer, sizeof(trailer));
    for (unsigned bad = 0; bad < 5u; bad++) {
        static uint8_t wrong[sizeof(file)];
        size_t length = size + 16u;
        memcpy(wrong, file, sizeof(file));
        if (bad == 0u) wrong[20000] ^= 4u;
        if (bad == 1u) length -= 128u;
        if (bad == 2u) wrong[size] = 'X';
        if (bad == 3u) wrong[5] = 0xFFu; /* starts outside itself */
        if (bad == 3u) { uint32_t sum = Crc32(0u, wrong, size); memcpy(wrong + size + 12u, &sum, 4u); }
        if (bad == 4u) length = 10u;
        put_file(&files, wrong, length);
        TEST_ASSERT_EQUAL(UPDATE_BAD_FILE, Update_Install(&files, &flash));
        TEST_ASSERT_FALSE(there(&files, UPDATE_PATH));
        TEST_ASSERT_TRUE(there(&files, UPDATE_PATH ".bad"));
        TEST_ASSERT_EQUAL_HEX8(0x5A, s_flash[1][0]);
    }
    TEST_ASSERT_TRUE(FatFiles_Unmount());
}

/* What pack_firmware.py made from the real build, if it is given. */
static void test_the_built_firmware(void) {
    const char *path = getenv("DOCK_BIN");
    if (!path) TEST_IGNORE_MESSAGE("no DOCK_BIN");
    static _Alignas(4) uint8_t file[2u << 20];
    FILE *f = fopen(path, "rb");
    TEST_ASSERT_NOT_NULL(f);
    size_t size = fread(file, 1, sizeof(file), f);
    fclose(f);
    TEST_ASSERT_TRUE(size >= 16u + 8u);
    uint32_t initial_stack;
    memcpy(&initial_stack, file, sizeof(initial_stack));
    TEST_ASSERT_EQUAL_HEX32(0x20270000u, initial_stack);
    const uint32_t *trailer = (const void *)(file + size - 16u);
    TEST_ASSERT_EQUAL_HEX32(UPDATE_MAGIC, trailer[0]);
    TEST_ASSERT_EQUAL(size - 16u, trailer[1]);
    TEST_ASSERT_EQUAL_HEX32(Crc32(0u, file, size - 16u), trailer[3]);
    TEST_ASSERT_EQUAL(0, (size - 16u) % UPDATE_BLOCK);
}

static void test_lights(void) {
    static const DockMood moods[] = { MOOD_RESTING, MOOD_LOADING, MOOD_NEEDS_PLAYER, MOOD_COPYING, MOOD_REPAIRING, MOOD_DONE, MOOD_FAILED };
    Light lights[LIGHTS];
    for (unsigned m = 0; m < sizeof(moods) / sizeof(moods[0]); m++) {
        unsigned most = 0;
        for (uint32_t ms = 0; ms < 100000; ms += 7) {
            DockView view = { .mood = moods[m], .permille = (uint16_t)(ms % 1001u) };
            Lights_Draw(&view, ms, lights);
            unsigned sum = 0;
            for (unsigned i = 0; i < LIGHTS; i++) sum += lights[i].red + lights[i].green + lights[i].blue;
            most = sum > most ? sum : most;
        }
        TEST_ASSERT_LESS_THAN(5 * 240, most); /* about 5 x 19 mA at most */
        TEST_ASSERT_TRUE(moods[m] == MOOD_RESTING ? most == 0 : most > 30);
    }
    DockView view = { .mood = MOOD_COPYING, .permille = 600 };
    Lights_Draw(&view, 1200, lights);
    TEST_ASSERT_EQUAL(lights[0].red, lights[2].red);
    TEST_ASSERT_GREATER_THAN(lights[3].red, lights[2].red);
    TEST_ASSERT_EQUAL(0, lights[4].red);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    s_pcm = make_pcm(DISC);
    s_image = malloc(CARD * 512u);
    s_seen = malloc(READER_WINDOW * 4u);
    UNITY_BEGIN();
    RUN_TEST(test_player_first_then_disc);
    RUN_TEST(test_disc_first_then_player);
    RUN_TEST(test_one_disc_after_another);
    RUN_TEST(test_case_only_rerip_on_fat);
    RUN_TEST(test_which_names_are_one_file);
    RUN_TEST(test_moving_in_the_simulator);
    RUN_TEST(test_moving_on_a_card);
    RUN_TEST(test_a_move_that_is_cut_short);
    RUN_TEST(test_taken_away_and_put_back);
    RUN_TEST(test_cradle_power_during_blocked_read);
    RUN_TEST(test_taken_away_during_power_cycle);
    RUN_TEST(test_charge_follows_supply);
    RUN_TEST(test_drive_cannot_read_audio);
    RUN_TEST(test_final_flush_failed);
    RUN_TEST(test_player_refuses_eject);
    RUN_TEST(test_the_button);
    RUN_TEST(test_bad_cables);
    RUN_TEST(test_other_things_in_the_way);
    RUN_TEST(test_a_slow_place_does_not_stop_the_copy);
    RUN_TEST(test_a_timeout_while_encoding_reclaims_the_partial_file);
    RUN_TEST(test_a_fresh_copy_waits_for_a_song_it_lacks);
    RUN_TEST(test_a_fresh_copy_goes_on_when_the_player_is_back);
    RUN_TEST(test_the_player_gets_its_time_after_a_silence);
    RUN_TEST(test_slow_spinup);
    RUN_TEST(test_spinup_past_the_deadline);
    RUN_TEST(test_idle_drive_does_not_need_tray_events);
    RUN_TEST(test_a_silent_tray_query_during_recovery);
    RUN_TEST(test_a_second_press_while_waiting_to_eject);
    RUN_TEST(test_the_next_disc_after_giving_up);
    RUN_TEST(test_silent_while_finding_the_disc);
    RUN_TEST(test_three_stops_outside_songs);
    RUN_TEST(test_a_disc_can_only_stop_the_drive_so_often);
    RUN_TEST(test_a_song_that_always_stops_the_drive);
    RUN_TEST(test_the_partly_sign_goes_with_the_player);
    RUN_TEST(test_a_drive_that_does_not_come_back);
    RUN_TEST(test_a_drive_that_never_answers_a_read);
    RUN_TEST(test_the_button_when_the_drive_is_silent);
    RUN_TEST(test_exfat);
    RUN_TEST(test_interrupted_bad_update_rename);
    RUN_TEST(test_new_firmware);
    RUN_TEST(test_the_built_firmware);
    RUN_TEST(test_lights);
    int result = UNITY_END();
    const char *keep = getenv("KEEP_CARD"); /* to let another system check the volume */
    if (keep) {
        setUp();
        if (strstr(keep, "exfat")) format(FM_EXFAT);
        s_here = true, put_disc_in(), live(8000);
        FILE *file = fopen(keep, "wb");
        fwrite(s_image, 1, CARD * 512u, file), fclose(file);
    }
    free(s_pcm), free(s_image), free(s_seen);
    return result;
}
