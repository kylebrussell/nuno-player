/* Whole discs, from the contents list to finished files on a card. */
#include "ripper.h"
#include "names_db.h"
#include "posix_files.h"
#include "test_disc_pcm.h"
#include "unity.h"

#include "FLAC/stream_decoder.h"
#include "FLAC/metadata.h"

#include <dirent.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#define DISC 9000u
static const uint32_t START[] = { 0, 2500, 2800, 6000, DISC };

static uint8_t *s_pcm;
static uint32_t *s_seen;
static SimDrive s_drive;
static PosixCard s_card;
static Ripper s_ripper;
static RipHost s_host;
static RipSettings s_settings;
static RipStatus s_last;
static unsigned s_reports, s_stop_at;
static uint16_t s_highest;
static uint8_t s_text[4096];
static bool s_faults;

static bool report(void *context, const RipStatus *status) {
    (void)context;
    TEST_ASSERT_EQUAL_HEX32(RIP_STATUS_MAGIC, status->magic);
    TEST_ASSERT_LESS_OR_EQUAL(1000, status->permille);
    if (status->stage == RIP_STAGE_COPYING) {
        TEST_ASSERT_GREATER_OR_EQUAL(s_highest, status->permille); /* never backwards */
        s_highest = status->permille;
    }
    s_last = *status;
    return ++s_reports != s_stop_at;
}

static uint32_t now_ms(void *context) {
    (void)context;
    return (uint32_t)(s_drive.busy_us / 1000u);
}

static void run_shell(const char *command) { TEST_ASSERT_EQUAL(0, system(command)); }

void setUp(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    load_disc(&s_drive, s_pcm, START, 4);
    s_drive.cd_text = s_text;
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 4);
    char command[1200];
    memset(&s_card, 0, sizeof(s_card));
    snprintf(s_card.root, sizeof(s_card.root), "%s", s_faults ? "card_faults" : "card_all");
    snprintf(command, sizeof(command), "rm -rf %s && mkdir %s", s_card.root, s_card.root);
    run_shell(command);
    s_host = (RipHost){ .drive = &s_drive.mmc, .files = PosixFiles(&s_card), .now_ms = now_ms, .report = report };
    RipSettings_Default(&s_settings);
    s_reports = s_stop_at = 0;
    s_highest = 0;
}
void tearDown(void) {}

static RipResult rip(bool again) {
    s_highest = 0;
    s_reports = 0;
    return Ripper_Run(&s_ripper, &s_host, &s_settings, s_seen, again);
}

/* --- A look at the finished files --- */

typedef struct { uint8_t *pcm; size_t size; char tags[4096]; FLAC__uint64 samples; bool md5; } Heard;

static FLAC__StreamDecoderWriteStatus heard_audio(const FLAC__StreamDecoder *d, const FLAC__Frame *frame, const FLAC__int32 *const in[], void *context) {
    (void)d;
    Heard *heard = context;
    for (unsigned i = 0; i < frame->header.blocksize; i++) {
        for (unsigned side = 0; side < 2; side++) {
            heard->pcm[heard->size++] = (uint8_t)in[side][i];
            heard->pcm[heard->size++] = (uint8_t)((uint32_t)in[side][i] >> 8);
        }
    }
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void heard_tags(const FLAC__StreamDecoder *d, const FLAC__StreamMetadata *block, void *context) {
    (void)d;
    Heard *heard = context;
    if (block->type == FLAC__METADATA_TYPE_STREAMINFO) heard->samples = block->data.stream_info.total_samples;
    if (block->type != FLAC__METADATA_TYPE_VORBIS_COMMENT) return;
    for (unsigned i = 0; i < block->data.vorbis_comment.num_comments; i++) {
        strcat(heard->tags, (const char *)block->data.vorbis_comment.comments[i].entry);
        strcat(heard->tags, "\n");
    }
}

static void heard_error(const FLAC__StreamDecoder *d, FLAC__StreamDecoderErrorStatus status, void *context) {
    (void)d, (void)status, (void)context;
    TEST_FAIL_MESSAGE("damaged FLAC file");
}

static Heard listen(const char *path) {
    char full[2048];
    Heard heard = { .pcm = malloc(DISC * 2352u + 65536u) };
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
    FLAC__stream_decoder_set_md5_checking(d, true);
    FLAC__stream_decoder_set_metadata_respond(d, FLAC__METADATA_TYPE_VORBIS_COMMENT);
    TEST_ASSERT_EQUAL_MESSAGE(FLAC__STREAM_DECODER_INIT_STATUS_OK,
        FLAC__stream_decoder_init_file(d, full, heard_audio, heard_tags, heard_error, &heard), full);
    TEST_ASSERT_TRUE(FLAC__stream_decoder_process_until_end_of_stream(d));
    heard.md5 = FLAC__stream_decoder_finish(d);
    FLAC__stream_decoder_delete(d);
    return heard;
}

static void check_track(const char *path, unsigned index) {
    Heard heard = listen(path);
    uint32_t sectors = START[index + 1] - START[index];
    TEST_ASSERT_TRUE(heard.md5);
    TEST_ASSERT_EQUAL_UINT64(sectors * 588u, heard.samples);
    TEST_ASSERT_EQUAL_size_t(sectors * 2352u, heard.size);
    /* All but the last six samples of the disc, which the drive cannot reach. */
    TEST_ASSERT_EQUAL(0, memcmp(heard.pcm, s_pcm + START[index] * 2352u, heard.size - (index == 3 ? 24u : 0u)));
    free(heard.pcm);
}

static void check_disc(const char *folder) {
    static const char *const names[] = { "01 One", "02 Two", "03 Three", "04 Four" };
    char path[1024];
    for (unsigned i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "%s/%s.flac", folder, names[i]);
        check_track(path, i);
    }
}

static unsigned files_in(const char *path) {
    char full[2048];
    unsigned count = 0;
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    DIR *folder = opendir(full);
    for (struct dirent *entry; folder && (entry = readdir(folder));) count += entry->d_name[0] != '.';
    if (folder) closedir(folder);
    return count;
}

static void slurp(const char *path, char *out, size_t room) {
    char full[2048];
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    FILE *file = fopen(full, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, full);
    out[fread(out, 1, room - 1, file)] = '\0';
    fclose(file);
}

/* --- Tests --- */

static void test_a_disc_from_start_to_finish(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_EQUAL(RIP_STAGE_DONE, s_last.stage);
    TEST_ASSERT_EQUAL(1000, s_last.permille);
    TEST_ASSERT_EQUAL(4, s_last.tracks);
    TEST_ASSERT_FALSE(s_drive.locked);

    Heard heard = listen("/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "TITLE=Two\nARTIST=Someone\nALBUM=Test Disc\nALBUMARTIST=Someone\nTRACKNUMBER=2\nTRACKTOTAL=4\n"));
    float track = 0, album = 0;
    TEST_ASSERT_EQUAL(1, sscanf(strstr(heard.tags, "REPLAYGAIN_TRACK_GAIN="), "REPLAYGAIN_TRACK_GAIN=%f dB", &track));
    TEST_ASSERT_EQUAL(1, sscanf(strstr(heard.tags, "REPLAYGAIN_ALBUM_GAIN="), "REPLAYGAIN_ALBUM_GAIN=%f dB", &album));
    TEST_ASSERT_FLOAT_WITHIN(3.0f, -3.0f, track + 2.0f); /* these tones are near -16 LUFS */
    TEST_ASSERT_FLOAT_WITHIN(1.0f, track, album);
    TEST_ASSERT_TRUE(album != 0.0f);
    float track_peak, album_peak;
    TEST_ASSERT_EQUAL(1, sscanf(strstr(heard.tags, "REPLAYGAIN_TRACK_PEAK="), "REPLAYGAIN_TRACK_PEAK=%f", &track_peak));
    TEST_ASSERT_EQUAL(1, sscanf(strstr(heard.tags, "REPLAYGAIN_ALBUM_PEAK="), "REPLAYGAIN_ALBUM_PEAK=%f", &album_peak));
    TEST_ASSERT_FLOAT_WITHIN(0.000001f, s_ripper.track[1].peak / 32768.0f, track_peak);
    TEST_ASSERT_TRUE(album_peak >= track_peak && album_peak <= 1.0f);
    free(heard.pcm);

    char log[8192], id[64];
    snprintf(id, sizeof(id), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    slurp(id, log, sizeof(log));
    TEST_ASSERT_NOT_NULL(strstr(log, "\ncomplete\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nnames cd-text\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "\ntoc 0 2500 2800 6000 9000\n"));
    char crc[32];
    snprintf(crc, sizeof(crc), "crc %08x", (unsigned)Crc32(0, s_pcm, 2500u * 2352u));
    TEST_ASSERT_NOT_NULL(strstr(log, crc));
}

static void test_the_same_disc_again(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    uint32_t before = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(before, s_drive.sectors_read);
    TEST_ASSERT_EQUAL(RIP_STAGE_ALREADY, s_last.stage);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* unless asked to */
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc");

    /* Someone deleted a song: only that one is copied. */
    unlink("card_all/Music/Someone/Test Disc/02 Two.flac");
    before = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(1000, s_drive.sectors_read - before);
    check_disc("/Music/Someone/Test Disc");
}

/* As dock/tools/nuno_discs.py does it. */
static void test_names_given_by_a_person(void) {
    s_drive.cd_text = NULL;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    char command[2048];
    snprintf(command, sizeof(command),
             "cd card_all && mkdir -p Music/Me && mv \"Music/Unknown Artist/\"* 'Music/Me/My Disc' && cd 'Music/Me/My Disc' && "
             "mv '01 Track 1.flac' '01 First Song.flac' && mv '04 Track 4.flac' '04 Mr. Last.flac' && cd ../../.. && "
             "sed -i.old -E 's/^names .*/names user/; s/^artist .*/artist Me/; s/^album .*/album My Disc/; "
             "s#/Music/Unknown Artist/Unknown Disc [0-9A-F]+#/Music/Me/My Disc#; s/Track 1/First Song/; s/Track 4/Mr. Last/' .nuno/rips/*.txt");
    run_shell(command);
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL_STRING("My Disc", s_last.album);
    TEST_ASSERT_EQUAL_STRING("Me", s_last.artist);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* they stay when it is copied again */
    TEST_ASSERT_EQUAL_STRING("My Disc", s_last.album);
    TEST_ASSERT_EQUAL(4, files_in("/Music/Me/My Disc"));
    TEST_ASSERT_TRUE(s_host.files.exists(s_host.files.context, "/Music/Me/My Disc/01 First Song.flac"));
    TEST_ASSERT_TRUE(s_host.files.exists(s_host.files.context, "/Music/Me/My Disc/04 Mr. Last.flac"));
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));

    /* The disc's own names win when it is copied again, but not the display before that. */
    s_drive.cd_text = s_text;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL_STRING("My Disc", s_last.album);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    check_disc("/Music/Someone/Test Disc");
}

static void test_carrying_on_after_an_interruption(void) {
    unsigned stops = 0;
    for (unsigned stop = 1;; stop += 71) {
        setUp();
        s_stop_at = stop;
        RipResult result = rip(false);
        if (result == RIP_DONE) break; /* it was finished before that */
        TEST_ASSERT_EQUAL(RIP_STOPPED, result);
        stops++;
        TEST_ASSERT_EQUAL_STRING("Stopped", s_last.message);
        TEST_ASSERT_FALSE(s_drive.locked);
        s_stop_at = 0;
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        check_disc("/Music/Someone/Test Disc");
    }
    TEST_ASSERT_GREATER_THAN(10, stops);
}

static void test_damage(void) {
    s_drive.scratches = 2;
    s_drive.scratch[0] = (Scratch){ .first = 100, .count = 50, .wrong = 0.4 };
    s_drive.scratch[1] = (Scratch){ .first = 3000, .count = 2, .unreadable = true };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_track("/Music/Someone/Test Disc/01 One.flac", 0);
    check_track("/Music/Someone/Test Disc/02 Two.flac", 1);
    check_track("/Music/Someone/Test Disc/04 Four.flac", 3);
    TEST_ASSERT_EQUAL(3, s_last.doubtful);
    char log[8192], id[64];
    snprintf(id, sizeof(id), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    slurp(id, log, sizeof(log));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nspot 3 199 3\n"));

    /* Resume with track 3 already saved. Reusing it must keep its warning. */
    s_drive.scratches = 0;
    s_host.files.remove(s_host.files.context, "/Music/Someone/Test Disc/04 Four.flac");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(3, s_last.doubtful);
    slurp(id, log, sizeof(log));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nspot 3 199 3\n"));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_EQUAL(0, s_last.doubtful);
    slurp(id, log, sizeof(log));
    TEST_ASSERT_NULL(strstr(log, "\nspot "));
}

static void test_a_drive_that_refuses_read_cd(void) {
    s_drive.refuse_audio = true;
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(false));
    TEST_ASSERT_LESS_THAN(10, s_reports); /* stop on the command error, not at the end of the track */
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_last.stage);
    TEST_ASSERT_EQUAL(0, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_FALSE(s_drive.locked);
    s_drive.refuse_audio = false;
    s_drive.has_c2 = false; /* refusing C2 alone is fine */
    s_settings.twice = false;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_TRUE(s_ripper.reader.twice);
    check_disc("/Music/Someone/Test Disc");
}

static void test_a_wholly_lost_track_does_not_replace_good_audio(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    /* The drive answers, but reports a medium error for every sector of track 1. */
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = START[1], .unreadable = true };
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(true));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc");
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(0, s_last.doubtful);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
}

static void test_long_table_of_contents(void) {
    uint32_t starts[TOC_MAX_TRACKS + 1];
    for (unsigned i = 0; i <= TOC_MAX_TRACKS; i++) starts[i] = i * 90u;
    load_disc(&s_drive, s_pcm, starts, TOC_MAX_TRACKS);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    unsigned before = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(before, s_drive.sectors_read);
    TEST_ASSERT_EQUAL(TOC_MAX_TRACKS, files_in(s_ripper.folder));
}

static void test_collision_on_a_later_track(void) {
    run_shell("mkdir -p 'card_all/Music/Someone/Test Disc' && printf original > 'card_all/Music/Someone/Test Disc/02 Two.flac'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    char contents[32];
    slurp("/Music/Someone/Test Disc/02 Two.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
    check_disc("/Music/Someone/Test Disc (2)");
}

static void test_no_free_album_folder(void) {
    Album album = { .artist = "Someone", .title = "Test Disc" };
    char folder[PATH_ROOM], path[PATH_ROOM + 32], contents[32];
    const DockFiles *files = &s_host.files;
    for (unsigned copy = 1; copy <= 20; copy++) {
        Album_Folder(&album, copy, folder);
        snprintf(path, sizeof(path), "%s/04 Four.flac", folder);
        TEST_ASSERT_TRUE(Files_MakeWayFor(files, path));
        DockFile *file = files->open(files->context, path, true);
        TEST_ASSERT_NOT_NULL(file);
        TEST_ASSERT_TRUE(files->write(file, "original", 8u));
        TEST_ASSERT_TRUE(files->close(file));
    }
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(0, s_drive.sectors_read);
    slurp(path, contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
}

static void test_a_stale_log_cannot_claim_replaced_music(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    run_shell("printf original > 'card_all/Music/Someone/Test Disc/02 Two.flac'");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    char contents[32];
    slurp("/Music/Someone/Test Disc/02 Two.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
}

static void test_a_full_or_failing_card(void) {
    s_card.free_bytes = 10u * 1024u * 1024u;
    TEST_ASSERT_EQUAL(RIP_CARD_FULL, rip(false));
    TEST_ASSERT_EQUAL_STRING("The card is full", s_last.message);
    unsigned failures = 0;
    for (uint32_t writes = 1;; writes += 31) {
        setUp();
        s_card.writes_left = writes;
        RipResult result = rip(false);
        if (result == RIP_DONE) break; /* it needed fewer than that */
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, result);
        failures++;
        s_card.broken = false;
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
        check_disc("/Music/Someone/Test Disc");
    }
    TEST_ASSERT_GREATER_THAN(10, failures);
}

static void test_a_drive_that_disappears(void) {
    s_drive.gone_after = 7000;
    TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, rip(false));
    s_drive.gone = false, s_drive.gone_after = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
}

static void test_other_discs(void) {
    s_drive.data[0] = s_drive.data[1] = s_drive.data[2] = s_drive.data[3] = true;
    TEST_ASSERT_EQUAL(RIP_NO_AUDIO, rip(false));
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_last.stage);
    setUp();
    s_drive.empty = true;
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(false));

    /* No names anywhere. */
    setUp();
    s_drive.cd_text = NULL;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    char path[256];
    snprintf(path, sizeof(path), "/Music/Unknown Artist/Unknown Disc %08X/01 Track 1.flac", (unsigned)s_ripper.ids.freedb);
    check_track(path, 0);
    /* Once it has some, a fresh copy takes the place of the nameless one. */
    s_drive.cd_text = s_text;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(0, files_in("/Music/Unknown Artist"));
}

static void test_two_discs_with_the_same_name(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    static const uint32_t other[] = { 0, 2000, 2800, 6000, DISC };
    memcpy(s_drive.start, other, sizeof(other));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc (2)"));
    check_disc("/Music/Someone/Test Disc");
}

static void test_settings(void) {
    run_shell("mkdir -p card_all/.nuno && printf '# mine\\r\\ncheck = once\\r\\n eject=no\\noffset = -24\\nspeed = 8\\nnonsense\\n' > card_all/.nuno/dock.ini");
    RipSettings_Load(&s_settings, &s_host.files);
    TEST_ASSERT_FALSE(s_settings.twice);
    TEST_ASSERT_FALSE(s_settings.eject);
    TEST_ASSERT_TRUE(s_settings.offset_known);
    TEST_ASSERT_EQUAL(-24, s_settings.offset);
    TEST_ASSERT_EQUAL(8, s_settings.speed);
    run_shell("printf 'offset = 999999\\nspeed = 400\\ncheck =' > card_all/.nuno/dock.ini");
    RipSettings_Load(&s_settings, &s_host.files);
    TEST_ASSERT_TRUE(s_settings.twice);
    TEST_ASSERT_FALSE(s_settings.offset_known);
    TEST_ASSERT_EQUAL(0, s_settings.speed);
}

/* Two halves, so that they can run side by side: "faults" are the slow ones. */
int main(int count, char **arguments) {
    s_faults = count > 1 && strcmp(arguments[1], "faults") == 0;
    s_pcm = make_pcm(DISC);
    s_seen = malloc(READER_WINDOW * 4u);
    UNITY_BEGIN();
    if (s_faults) {
        RUN_TEST(test_a_full_or_failing_card);
        RUN_TEST(test_a_drive_that_disappears);
    } else {
        RUN_TEST(test_a_disc_from_start_to_finish);
        RUN_TEST(test_the_same_disc_again);
        RUN_TEST(test_names_given_by_a_person);
        RUN_TEST(test_carrying_on_after_an_interruption);
        RUN_TEST(test_damage);
        RUN_TEST(test_a_drive_that_refuses_read_cd);
        RUN_TEST(test_a_wholly_lost_track_does_not_replace_good_audio);
        RUN_TEST(test_long_table_of_contents);
        RUN_TEST(test_collision_on_a_later_track);
        RUN_TEST(test_no_free_album_folder);
        RUN_TEST(test_a_stale_log_cannot_claim_replaced_music);
        RUN_TEST(test_other_discs);
        RUN_TEST(test_two_discs_with_the_same_name);
        RUN_TEST(test_settings);
    }
    int result = UNITY_END();
    free(s_pcm), free(s_seen);
    return result;
}
