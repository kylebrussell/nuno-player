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
/* Where each song starts. The parts that copy hundreds of times have a shorter disc. */
static uint32_t START[] = { 0, 2500, 2800, 6000, DISC };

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
static const char *s_part = "all"; /* they run side by side, each with a card of its own */
static ReaderSilences s_silences;
static const char *s_put_in_the_way; /* while the first song is copied */

static void run_shell(const char *command) { TEST_ASSERT_EQUAL_MESSAGE(0, system(command), command); }

static bool report(void *context, const RipStatus *status) {
    (void)context;
    TEST_ASSERT_EQUAL_HEX32(RIP_STATUS_MAGIC, status->magic);
    TEST_ASSERT_LESS_OR_EQUAL(1000, status->permille);
    if (status->stage == RIP_STAGE_COPYING) {
        TEST_ASSERT_GREATER_OR_EQUAL(s_highest, status->permille); /* never backwards */
        s_highest = status->permille;
    }
    s_last = *status;
    if (s_put_in_the_way && status->permille > 0) {
        char command[1200];
        snprintf(command, sizeof(command), "printf original > '%s%s'", s_card.root, s_put_in_the_way);
        run_shell(command);
        s_put_in_the_way = NULL;
    }
    return ++s_reports != s_stop_at;
}

static uint32_t now_ms(void *context) {
    (void)context;
    return (uint32_t)(s_drive.busy_us / 1000u);
}

void setUp(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    load_disc(&s_drive, s_pcm, START, 4);
    s_drive.cd_text = s_text;
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 4);
    char command[1200];
    memset(&s_card, 0, sizeof(s_card));
    snprintf(s_card.root, sizeof(s_card.root), "card_%s", s_part);
    snprintf(command, sizeof(command), "rm -rf %s && mkdir %s", s_card.root, s_card.root);
    run_shell(command);
    s_host = (RipHost){ .drive = &s_drive.mmc, .files = PosixFiles(&s_card), .now_ms = now_ms, .report = report };
    RipSettings_Default(&s_settings);
    s_reports = s_stop_at = 0;
    s_highest = 0;
    s_put_in_the_way = NULL;
    memset(&s_silences, 0, sizeof(s_silences));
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

static void read_log_of_disc(char log[8192]) {
    char path[64];
    snprintf(path, sizeof(path), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    slurp(path, log, 8192);
}

static uint32_t crc_of_file(const char *path) {
    static uint8_t data[16u << 20];
    char full[2048];
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    FILE *file = fopen(full, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, full);
    size_t size = fread(data, 1, sizeof(data), file);
    fclose(file);
    return Crc32(0u, data, size);
}

/* Changes a tag as another program could, but without moving anything. */
static void edit_file(const char *path, const char *from, const char *to) {
    static char head[16384];
    char full[2048];
    size_t size = strlen(from);
    TEST_ASSERT_EQUAL_size_t(size, strlen(to));
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    FILE *file = fopen(full, "r+b");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, full);
    size_t got = fread(head, 1, sizeof(head), file), at = 0;
    while (at + size <= got && memcmp(head + at, from, size) != 0) at++;
    TEST_ASSERT_TRUE_MESSAGE(at + size <= got, from);
    fseek(file, (long)at, SEEK_SET);
    fwrite(to, 1, size, file);
    fclose(file);
}

/* A command in the folder that stands for the card. */
static void on_card(const char *command) {
    char all[4096];
    snprintf(all, sizeof(all), "cd %s && %s", s_card.root, command);
    run_shell(all);
}

static void in_the_way(const char *path) { /* somebody's file, which has to stay as it is */
    char command[2048];
    snprintf(command, sizeof(command), "mkdir -p \"$(dirname '%s')\" && printf original > '%s'", path + 1, path + 1);
    on_card(command);
}

static void still_in_the_way(const char *path) {
    char contents[32];
    slurp(path, contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING_MESSAGE("original", contents, path);
}

static bool there(const char *path) { return s_host.files.look(&s_card, path) != FILE_MISSING; }

static unsigned hidden(void) { /* copies that are not finished */
    char full[2048];
    unsigned count = 0;
    snprintf(full, sizeof(full), "%s" COPY_FOLDER, s_card.root);
    DIR *folder = opendir(full);
    for (struct dirent *entry; folder && (entry = readdir(folder));) {
        count += strcmp(entry->d_name, ".") != 0 && strcmp(entry->d_name, "..") != 0;
    }
    if (folder) closedir(folder);
    return count;
}

/* All of a track. With the drive's offset its first raw sector belongs to the one before too. */
static void ruin(unsigned scratch, unsigned track) {
    uint32_t first = START[track] + (track > 0u);
    s_drive.scratches = scratch + 1u;
    s_drive.scratch[scratch] = (Scratch){ .first = first, .count = START[track + 1] - first, .unreadable = true };
}

/* The disc has other names from now on. */
static void rename_disc(const char *album, const char *first) {
    const char *const titles[] = { first, "Two", "Three", "Four" };
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), album, "Someone", titles, NULL, 4);
}

static uint32_t OTHER[] = { 0, 2600, 2800, 6000, DISC };
static void use_short_discs(void) {
    static const uint32_t shorter[] = { 0, 160, 280, 400, 520 };
    memcpy(START, shorter, sizeof(START)), memcpy(OTHER, shorter, sizeof(OTHER));
    OTHER[1] = 170;
}
static void other_disc(bool in) { memcpy(s_drive.start, in ? OTHER : START, sizeof(START)); }

/* The button is pressed while song `song` is copied, counted from 1. */
static unsigned s_stop_in;
static bool report_until(void *context, const RipStatus *status) {
    (void)report(context, status);
    return !(status->track == s_stop_in && status->stage == RIP_STAGE_COPYING);
}
static void stop_in_song(unsigned song, bool again) {
    s_stop_in = song;
    s_host.report = report_until;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(again));
    s_host.report = report;
    TEST_ASSERT_EQUAL(1, hidden());
}

static void check_finished(const char *folder, unsigned albums) {
    check_disc(folder);
    TEST_ASSERT_EQUAL(4, files_in(folder));
    TEST_ASSERT_EQUAL(albums, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(0, hidden());
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
}

/* --- Whole discs --- */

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
    TEST_ASSERT_FLOAT_WITHIN(0.000001f, s_ripper.copy.track[1].peak / 32768.0f, track_peak);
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
    TEST_ASSERT_NOT_NULL(strstr(log, "\nfolder /Music/Someone/Test Disc\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, " file /Music/Someone/Test Disc/02 Two.flac\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, s_ripper.copy.track[1].sum));
    TEST_ASSERT_EQUAL(0, hidden());
}

static void test_the_same_disc_again(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    uint32_t before = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(before, s_drive.sectors_read);
    TEST_ASSERT_EQUAL(RIP_STAGE_ALREADY, s_last.stage);
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* unless asked to. The new one is there before the old one goes */
    check_finished("/Music/Someone/Test Disc (2)", 1);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    check_finished("/Music/Someone/Test Disc", 1);

    /* Someone deleted a song: only that one is copied. */
    on_card("rm 'Music/Someone/Test Disc/02 Two.flac'");
    before = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(1000, s_drive.sectors_read - before);
    check_finished("/Music/Someone/Test Disc", 1);

    /* Or the whole album, but not the log. */
    on_card("rm -r 'Music/Someone/Test Disc'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/Test Disc", 1);
}

static void test_names_given_by_a_person(void) {
    s_drive.cd_text = NULL;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    on_card("mkdir -p Music/Me && mv \"Music/Unknown Artist/\"* 'Music/Me/My Disc' && rmdir 'Music/Unknown Artist' && cd 'Music/Me/My Disc' && "
             "mv '01 Track 1.flac' '01 First Song.flac' && mv '04 Track 4.flac' '04 Mr. Last.flac' && cd ../../.. && "
             "sed -i.old -E 's/^names .*/names user/; s/^artist .*/artist Me/; s/^album .*/album My Disc/; "
             "s#/Music/Unknown Artist/Unknown Disc [0-9A-F]+#/Music/Me/My Disc#; s/Track 1/First Song/; s/Track 4/Mr. Last/' .nuno/rips/*.txt");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL_STRING("My Disc", s_last.album);
    TEST_ASSERT_EQUAL_STRING("Me", s_last.artist);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* they stay when it is copied again */
    TEST_ASSERT_EQUAL_STRING("My Disc", s_last.album);
    TEST_ASSERT_EQUAL(4, files_in("/Music/Me/My Disc (2)"));
    TEST_ASSERT_TRUE(there("/Music/Me/My Disc (2)/01 First Song.flac"));
    TEST_ASSERT_TRUE(there("/Music/Me/My Disc (2)/04 Mr. Last.flac"));
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));

    /* The disc's own names win when it is copied again, but not the display before that. */
    s_drive.cd_text = s_text;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL_STRING("My Disc", s_last.album);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    check_finished("/Music/Someone/Test Disc", 1);
    TEST_ASSERT_EQUAL(1, files_in("/Music")); /* nor an empty folder of the old names */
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
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(3, s_last.doubtful);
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
    TEST_ASSERT_EQUAL(0, files_in("/Music"));
    TEST_ASSERT_FALSE(s_drive.locked);
    s_drive.refuse_audio = false;
    s_drive.has_c2 = false; /* refusing C2 alone is fine */
    s_settings.twice = false;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_TRUE(s_ripper.reader.twice);
    check_disc("/Music/Someone/Test Disc");
}

static void test_long_table_of_contents(void) {
    uint32_t starts[TOC_MAX_TRACKS + 1];
    for (unsigned i = 0; i <= TOC_MAX_TRACKS; i++) starts[i] = i * 90u;
    load_disc(&s_drive, s_pcm, starts, TOC_MAX_TRACKS);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    unsigned before = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(before, s_drive.sectors_read);
    TEST_ASSERT_EQUAL(TOC_MAX_TRACKS, files_in(s_ripper.log.folder));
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
    other_disc(true);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc (2)"));
    check_disc("/Music/Someone/Test Disc");
}

/* The player goes by the tags and shows one album, but on the card each disc has a folder. */
static void test_a_set_of_discs(void) {
    s_drive.cd_text = NULL;
    for (unsigned disc = 1; disc <= 2; disc++) {
        char command[512];
        other_disc(disc == 2);
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        snprintf(command, sizeof(command), "sed -i.old -E 's/^names .*/names user/; s/^artist .*/artist Someone/; "
                 "s/^album .*/album The Set\\\ndiscnumber %u 2/' '.nuno/rips/%s.txt'", disc, s_ripper.ids.musicbrainz);
        on_card(command);
        TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* and these are the only names there are */
    }
    TEST_ASSERT_EQUAL(1, files_in("/Music"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/The Set"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/The Set (Disc 2)"));
    Heard heard = listen("/Music/Someone/The Set (Disc 2)/2-03 Track 3.flac");
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "ALBUM=The Set\n"));
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "DISCNUMBER=2\nDISCTOTAL=2\n"));
    free(heard.pcm);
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

/* --- Copies that were stopped --- */

static void test_carrying_on_after_an_interruption(void) {
    unsigned stops = 0;
    for (unsigned stop = 1;; stop += 71) {
        setUp();
        s_stop_at = stop;
        RipResult result = rip(false);
        if (result == RIP_DONE) break; /* it was finished before that */
        TEST_ASSERT_EQUAL(RIP_STOPPED, result);
        stops++;
        TEST_ASSERT_EQUAL_STRING("Put the disc back to finish", s_last.message);
        TEST_ASSERT_FALSE(s_drive.locked);
        TEST_ASSERT_EQUAL(0, files_in("/Music")); /* nothing that isn't finished */
        s_stop_at = 0;
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_finished("/Music/Someone/Test Disc", 1);
    }
    TEST_ASSERT_GREATER_THAN(10, stops);
}

static void test_songs_are_not_copied_twice(void) {
    stop_in_song(4, false);
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(7500, s_drive.sectors_read - read); /* 3000, twice */
    check_finished("/Music/Someone/Test Disc", 1);
    Heard first = listen("/Music/Someone/Test Disc/01 One.flac"), last = listen("/Music/Someone/Test Disc/04 Four.flac");
    TEST_ASSERT_EQUAL(0, strncmp(strstr(first.tags, "REPLAYGAIN_ALBUM"), strstr(last.tags, "REPLAYGAIN_ALBUM"), 60));
    TEST_ASSERT_NULL(strstr(first.tags, "ALBUM_GAIN=+00.00"));
    free(first.pcm), free(last.pcm);
}

static void test_the_button_was_held(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    rename_disc("New Disc", "One");
    stop_in_song(3, true);
    TEST_ASSERT_TRUE(s_ripper.noted);
    check_disc("/Music/Someone/Test Disc"); /* as it was */
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false)); /* nobody has to hold it again */
    TEST_ASSERT_LESS_THAN(2u * (DISC - 2800u) + 1500u, s_drive.sectors_read - read);
    check_finished("/Music/Someone/New Disc", 1);

    /* Held while there is an unfinished copy, it means all of it. */
    on_card("rm -r Music .nuno/rips");
    stop_in_song(3, false);
    read = s_drive.sectors_read;
    stop_in_song(2, true);
    TEST_ASSERT_GREATER_THAN(2u * 2500u, s_drive.sectors_read - read);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/New Disc", 1);
}

static void test_a_stopped_disc_and_others(void) {
    stop_in_song(3, false);
    other_disc(true);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false)); /* with the same names */
    TEST_ASSERT_EQUAL(1, hidden());
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    other_disc(false);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/Test Disc (2)", 2);
}

static void test_the_names_of_a_stopped_copy(void) {
    /* Without a song there is nothing to go on with, so the best names count. */
    stop_in_song(1, false);
    rename_disc("New Disc", "One");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/New Disc", 1);
    /* An album doesn't get two kinds of names. */
    setUp();
    stop_in_song(3, false);
    rename_disc("New Disc", "Uno");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    check_finished("/Music/Someone/Test Disc", 1);
}

/* Names can be anything that somebody typed. They are read back from the progress as they were. */
static void test_strange_names(void) {
    static const char *const titles[] = { "  Two spaces", "to /Music/Else", "3 to 4 file", "missing 2 title x" };
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "fresh", "adding /Music/x", titles, titles, 4);
    stop_in_song(4, false);
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(7500, s_drive.sectors_read - read);
    TEST_ASSERT_FALSE(s_ripper.copy.fresh || s_ripper.copy.adding);
    TEST_ASSERT_EQUAL(4, files_in("/Music/adding -Music-x/fresh"));
    Heard heard = listen("/Music/adding -Music-x/fresh/01   Two spaces.flac");
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "TITLE=  Two spaces\nARTIST=  Two spaces\nALBUM=fresh\n"));
    free(heard.pcm);
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

/* Something happened to a hidden song. It can't go to /Music like that. */
static void test_a_hidden_song_that_is_not_what_it_was(void) {
    static const char *const what[] = { "rm %s", "printf original | tee %s > /dev/null", "cp .nuno/copying/*/album/02* %s" };
    for (unsigned i = 0; i < 3; i++) {
        char command[256];
        setUp();
        stop_in_song(4, false);
        snprintf(command, sizeof(command), what[i], ".nuno/copying/*/album/01*");
        on_card(command);
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_finished("/Music/Someone/Test Disc", 1);
    }
}

static void test_things_in_the_hidden_folder(void) {
    stop_in_song(3, false);
    on_card("cd .nuno/copying && touch .DS_Store ._x && mkdir empty && for d in */album; do touch \"$d/.DS_Store\" \"$d/05 What.flac\"; done; true");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_FALSE(there("/Music/Someone/Test Disc/.DS_Store") || there("/Music/Someone/Test Disc/05 What.flac"));
    TEST_ASSERT_EQUAL(2, hidden()); /* files next to our folders are none of our business */
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));

    /* Nor is a folder whose name is not that of its disc. */
    setUp();
    stop_in_song(3, false);
    on_card("cd .nuno/copying && cp -R * spare");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(1, hidden());
    TEST_ASSERT_TRUE(there("/.nuno/copying/spare/album/01 One.flac"));
}

static MoveResult no_move(void *context, const char *from, const char *to) {
    (void)context, (void)from, (void)to;
    return MOVE_FAILED;
}

/* All was copied, and only then a song went. The album waits until it is whole again. */
static void test_a_song_that_goes_before_the_move(void) {
    s_host.files.move = no_move;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_host.files = PosixFiles(&s_card);
    on_card("grep -q '^to /Music/Someone/Test Disc$' .nuno/copying/*/progress.txt && rm .nuno/copying/*/album/02*");
    in_the_way("/Music/Someone/Test Disc/01 One.flac"); /* and that folder is gone too */
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(1500, s_drive.sectors_read - read);
    still_in_the_way("/Music/Someone/Test Disc/01 One.flac");
    check_finished("/Music/Someone/Test Disc (2)", 2);
}

static bool cut_before_tagging(void *context, const RipStatus *status) {
    if (status->stage == RIP_STAGE_FINISHING) s_card.broken = true;
    return report(context, status);
}

/* The earlier "ready" does not cover a song that had to be copied again. */
static void test_a_second_cut_before_tagging_a_replacement(void) {
    s_host.files.move = no_move;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_host.files = PosixFiles(&s_card);
    on_card("rm .nuno/copying/*/album/02*");
    s_host.report = cut_before_tagging;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_card.broken = false;
    s_host.report = report;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    Heard first = listen("/Music/Someone/Test Disc/01 One.flac"), second = listen("/Music/Someone/Test Disc/02 Two.flac");
    const char *gain = strstr(first.tags, "REPLAYGAIN_ALBUM_GAIN=");
    TEST_ASSERT_NOT_NULL(gain);
    TEST_ASSERT_EQUAL_STRING_LEN(gain, strstr(second.tags, "REPLAYGAIN_ALBUM_GAIN="), 60);
    TEST_ASSERT_NULL(strstr(second.tags, "ALBUM_PEAK=0.000000"));
    free(first.pcm), free(second.pcm);
}

static void test_too_little_room(void) {
    s_card.free_bytes = 10u * 1024u * 1024u;
    TEST_ASSERT_EQUAL(RIP_CARD_FULL, rip(false));
    TEST_ASSERT_EQUAL_STRING("The card is full", s_last.message);
    TEST_ASSERT_EQUAL(0, hidden());
}

static char s_partial[PATH_ROOM];
static bool room_after_cleanup(void *context, uint64_t *bytes) {
    (void)context;
    *bytes = there(s_partial) ? 5u << 20 : 16u << 20;
    return true;
}

/* An unplugged card can still hold most of the song that was being written. */
static void test_room_to_retry_a_half_written_song(void) {
    stop_in_song(4, false);
    snprintf(s_partial, sizeof(s_partial), "%s/album/04 Four.flac", s_ripper.place);
    in_the_way(s_partial);
    s_host.files.free_bytes = room_after_cleanup;
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(7500, s_drive.sectors_read - read);
    check_finished("/Music/Someone/Test Disc", 1);
}

static unsigned s_full; /* there is room for a disc once there are fewer hidden copies than this */
static bool room_left(void *context, uint64_t *bytes) {
    (void)context;
    if (!s_full) return false;
    *bytes = hidden() < s_full ? 1u << 30 : 5u << 20;
    return true;
}

static void test_unfinished_copies_make_room(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    char ready[256];
    static const uint32_t discs[3][5] = { { 0, 2100, 2800, 6000, DISC }, { 0, 2200, 2800, 6000, DISC }, { 0, 2300, 2800, 6000, DISC } };
    for (unsigned i = 0; i < 3; i++) {
        memcpy(s_drive.start, discs[i], sizeof(START));
        s_stop_in = 3, s_host.report = report_until;
        TEST_ASSERT_EQUAL(RIP_STOPPED, rip(false));
        s_host.report = report;
        if (i == 0) snprintf(ready, sizeof(ready), "%s", s_ripper.place);
    }
    TEST_ASSERT_EQUAL(3, hidden());
    other_disc(true);
    s_host.files.free_bytes = room_left;
    s_full = 0; /* the card didn't answer, so there's no reason to evict anything */
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(3, hidden());
    s_full = 3; /* so one has to go, and no more than that */
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(2, hidden());
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));

    /* This disc's own copy stays, and so does one that is on its way to /Music. */
    s_host.files = PosixFiles(&s_card);
    memcpy(s_drive.start, discs[there(ready) ? 0 : 1], sizeof(START));
    uint32_t read = s_drive.sectors_read;
    s_host.files.free_bytes = room_left;
    s_full = 1;
    TEST_ASSERT_EQUAL(RIP_CARD_FULL, rip(false));
    TEST_ASSERT_EQUAL(1, hidden());
    TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(13500, s_drive.sectors_read - read); /* its first two songs were still there */
    TEST_ASSERT_EQUAL(0, hidden());
    TEST_ASSERT_EQUAL(3, files_in("/Music/Someone"));
    check_disc("/Music/Someone/Test Disc");
}

/* --- Songs that cannot be read --- */

static void test_a_lost_song_does_not_hold_up_the_others(void) {
    char log[8192];
    ruin(0, 2);
    for (unsigned attempt = 0; attempt < 2; attempt++) { /* the second time it asks for that song only */
        uint32_t read = s_drive.sectors_read;
        uint64_t busy = s_drive.busy_us;
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL_STRING("Song 3 can't be read.", s_last.message);
        TEST_ASSERT_EQUAL(1, s_last.unread);
        TEST_ASSERT_EQUAL(1000, s_last.permille);
        TEST_ASSERT_EQUAL(3, files_in("/Music/Someone/Test Disc"));
        if (attempt == 0) TEST_ASSERT_GREATER_THAN(950, s_highest); /* the song left out is not work left over */
        check_track("/Music/Someone/Test Disc/01 One.flac", 0);
        check_track("/Music/Someone/Test Disc/02 Two.flac", 1);
        check_track("/Music/Someone/Test Disc/04 Four.flac", 3);
        read_log_of_disc(log);
        TEST_ASSERT_NOT_NULL(strstr(log, "\nmissing 3 title Three\n"));
        TEST_ASSERT_NOT_NULL(strstr(log, "\ncomplete\n"));
        TEST_ASSERT_LESS_THAN(240, (s_drive.busy_us - busy) / 1000000u);
        if (attempt == 1) TEST_ASSERT_LESS_THAN(100, s_drive.sectors_read - read);
    }
    /* Whoever insists gets all of it again, not just what is missing. */
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_GREATER_THAN(2u * (DISC - 3200u), s_drive.sectors_read - read);
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(0, s_last.unread);
    check_disc("/Music/Someone/Test Disc (2)");
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    read_log_of_disc(log);
    TEST_ASSERT_NULL(strstr(log, "\nmissing "));
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));

    /* The album is as loud as if it had been copied in one go. */
    Heard late = listen("/Music/Someone/Test Disc (2)/03 Three.flac"), early = listen("/Music/Someone/Test Disc (2)/01 One.flac");
    char gain[2][40];
    TEST_ASSERT_EQUAL(1, sscanf(strstr(late.tags, "REPLAYGAIN_ALBUM_GAIN="), "%39[^\n]", gain[0]));
    TEST_ASSERT_EQUAL(1, sscanf(strstr(early.tags, "REPLAYGAIN_ALBUM_GAIN="), "%39[^\n]", gain[1]));
    TEST_ASSERT_EQUAL_STRING(gain[0], gain[1]);
    free(late.pcm), free(early.pcm);
}

/* Half an album is no replacement for a whole one. */
static void test_a_fresh_copy_that_lacks_a_song_waits(void) {
    char before[8192], after[8192];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    read_log_of_disc(before);
    rename_disc("New Disc", "One");
    ruin(0, 0); /* the drive answers, but reports a medium error for every sector */
    for (unsigned attempt = 0; attempt < 2; attempt++) {
        uint32_t read = s_drive.sectors_read;
        TEST_ASSERT_EQUAL(RIP_OLD_KEPT, rip(attempt == 0));
        TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_last.stage);
        TEST_ASSERT_EQUAL(1, s_last.unread);
        TEST_ASSERT_EQUAL_STRING("Song 1 can't be read. Old copy kept.", s_last.message);
        if (attempt == 1) TEST_ASSERT_LESS_THAN(100, s_drive.sectors_read - read);
        TEST_ASSERT_TRUE(s_ripper.reader.c2); /* learned from another song */
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
        check_disc("/Music/Someone/Test Disc");
        read_log_of_disc(after);
        TEST_ASSERT_EQUAL_STRING(before, after);
        TEST_ASSERT_EQUAL(1, hidden());
    }
    s_drive.scratches = 0; /* cleaned */
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_LESS_THAN(5500, s_drive.sectors_read - read);
    check_finished("/Music/Someone/New Disc", 1);

    /* If the old one went meanwhile, there is nothing to wait for. */
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_OLD_KEPT, rip(true));
    on_card("rm -r 'Music/Someone/New Disc'");
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL(3, files_in("/Music/Someone/New Disc"));
    TEST_ASSERT_EQUAL(0, hidden());
    /* And a song that the old one never had is no reason to wait either. */
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_EQUAL(3, files_in("/Music/Someone/New Disc (2)"));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
}

static void test_nothing_can_be_read(void) {
    char before[8192], after[8192];
    for (unsigned i = 0; i < 4; i++) ruin(i, i);
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(false));
    TEST_ASSERT_EQUAL_STRING("Can't read this disc", s_last.message);
    TEST_ASSERT_FALSE(there("/Music")); /* no empty folders */
    TEST_ASSERT_EQUAL(0, hidden());
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    read_log_of_disc(before);
    rename_disc("Disco", "Uno");
    for (unsigned i = 0; i < 4; i++) ruin(i, i);
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(true));
    read_log_of_disc(after);
    TEST_ASSERT_EQUAL_STRING(before, after);
    check_finished("/Music/Someone/Test Disc", 1);
}

static void test_a_late_song_gets_the_names_of_its_album(void) {
    for (unsigned stopped = 0; stopped < 2; stopped++) {
        setUp();
        ruin(0, 2);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        /* The desktop program gives it other names than the disc has. */
        on_card("mkdir -p Music/Me && mv 'Music/Someone/Test Disc' 'Music/Me/My Disc' && "
                  "sed -i.old -E 's/^names .*/names user/; s/^artist .*/artist Me/; s/^album .*/album My Disc/; "
                  "s#/Music/Someone/Test Disc#/Music/Me/My Disc#; s#title Three#title Third: AC/DC#' .nuno/rips/*.txt");
        s_drive.scratches = 0;
        if (stopped) { /* and an interruption does not lose them */
            s_stop_at = 20;
            TEST_ASSERT_EQUAL(RIP_STOPPED, rip(false));
            s_stop_at = 0;
        }
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_EQUAL(4, files_in("/Music/Me/My Disc"));
        Heard heard = listen("/Music/Me/My Disc/03 Third - AC-DC.flac");
        TEST_ASSERT_NOT_NULL(strstr(heard.tags, "TITLE=Third: AC/DC\nARTIST=Me\nALBUM=My Disc\nALBUMARTIST=Me\nTRACKNUMBER=3\n"));
        free(heard.pcm);
        char log[8192];
        read_log_of_disc(log);
        TEST_ASSERT_NOT_NULL(strstr(log, "\nnames user\nartist Me\nalbum My Disc\n"));
        TEST_ASSERT_EQUAL(0, hidden());
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }
}

/* The folder stays the same, so only the titles tell that somebody has been there. */
static void test_a_late_song_that_is_renamed_half_way(void) {
    ruin(0, 1), ruin(1, 2);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    s_drive.scratches = 0;
    stop_in_song(3, false);
    on_card("sed -i.old 's/^missing 2 title .*/missing 2 title Second/' .nuno/rips/*.txt");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_track("/Music/Someone/Test Disc/02 Second.flac", 1);
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_EQUAL(0, hidden());
}

/* Somebody's file has the name of one that comes late, so it gets a folder of its own. It has to stay there
 * when the next one comes. */
static void test_a_late_song_in_another_folder(void) {
    ruin(0, 1), ruin(1, 2);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    ruin(0, 2);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    check_track("/Music/Someone/Test Disc (2)/02 Two.flac", 1);
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_track("/Music/Someone/Test Disc/03 Three.flac", 2);
    check_track("/Music/Someone/Test Disc (2)/02 Two.flac", 1);
    still_in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_EQUAL(0, hidden());
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

/* What is known about a song that is missing has to stay in the log until it comes. */
static void test_what_is_known_about_a_missing_song(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" }, *const guests[] = { "Someone", "A Guest", "Another", "Someone" };
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, guests, 4);
    ruin(0, 1);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    on_card("sed -i.old -E 's/^names .*/names user/; s/^(album .*)/\\1\\\nyear 1999\\\ngenre Polka/' .nuno/rips/*.txt");
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false)); /* still not */
    s_drive.cd_text = NULL;
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    Heard heard = listen("/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "TITLE=Two\nARTIST=A Guest\nALBUM=Test Disc\nALBUMARTIST=Someone\n"));
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "DATE=1999\nGENRE=Polka\n"));
    free(heard.pcm);
    char log[8192];
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL(strstr(log, "\nyear 1999\ngenre Polka\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nperformer 2 A Guest\ntitle 2 Two\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nperformer 3 Another\ntitle 3 Three\n"));
}

static void test_which_songs_are_missing(void) {
    static uint32_t starts[10];
    for (unsigned i = 0; i <= 9; i++) starts[i] = i * 1000u;
    load_disc(&s_drive, s_pcm, starts, 9);
    static const struct { unsigned first, count; const char *says; } lost[] = {
        { 4, 1, "Song 5 can't be read." }, { 4, 2, "Songs 5 and 6 can't be read." },
        { 2, 5, "Songs 3, 4, 5, 6 and 7 can't be read." }, { 2, 6, "6 songs can't be read." },
    };
    for (unsigned i = 0; i < 4; i++) {
        on_card("rm -rf Music .nuno");
        s_drive.scratches = 1;
        s_drive.scratch[0] = (Scratch){ .first = lost[i].first * 1000u, .count = lost[i].count * 1000u, .unreadable = true };
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL_STRING(lost[i].says, s_last.message);
        TEST_ASSERT_EQUAL(lost[i].count, s_last.unread);
        TEST_ASSERT_EQUAL(9u - lost[i].count, files_in(s_ripper.copy.folder));
    }
    /* All that is left out was there before. */
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 4000, .count = 2000, .unreadable = true };
    TEST_ASSERT_EQUAL(RIP_OLD_KEPT, rip(true));
    TEST_ASSERT_EQUAL_STRING("2 songs can't be read. Old copy kept.", s_last.message);
    on_card("rm -r .nuno/copying && rm Music/*/*/05*");
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false)); /* the log says it is there, but it isn't */
    TEST_ASSERT_EQUAL_STRING("Song 5 can't be read.", s_last.message);
    TEST_ASSERT_EQUAL(8, files_in("/Music/Unknown Artist") ? 8 : 0);
    TEST_ASSERT_EQUAL(0, hidden());
}

/* As the dock does it when the drive stops answering, without the USB around it. */
static RipResult rip_until_it_ends(bool again) {
    s_host.silences = &s_silences;
    RipResult result;
    while ((result = rip(again)) == RIP_DRIVE_GONE && s_silences.count < READER_SILENCES) {
        s_drive.gone = false;
        again = again && !s_ripper.noted;
    }
    return result;
}

static void test_a_drive_that_falls_silent(void) {
    /* 30 seconds are too short for 23 of these sectors, but not for one. */
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 3000, .count = 60, .slow_ms = 2000 };
    TEST_ASSERT_EQUAL(RIP_DONE, rip_until_it_ends(false));
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
    TEST_ASSERT_EQUAL(0, s_last.doubtful);
    check_disc("/Music/Someone/Test Disc");

    /* A song that stops it again and again is left out, the others are copied, and an
     * earlier album stays. */
    s_drive.scratch[0] = (Scratch){ .first = 2850, .count = 3000, .slow_ms = 60000 };
    s_drive.timeouts = 0;
    memset(&s_silences, 0, sizeof(s_silences));
    TEST_ASSERT_EQUAL(RIP_OLD_KEPT, rip_until_it_ends(true));
    TEST_ASSERT_EQUAL(READER_PATIENCE + 1u, s_drive.timeouts); /* once while it was at another song */
    TEST_ASSERT_EQUAL_STRING("Song 3 can't be read. Old copy kept.", s_last.message);
    check_disc("/Music/Someone/Test Disc");

    /* What is known about one disc says nothing about another. */
    other_disc(true);
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip_until_it_ends(false));
    TEST_ASSERT_EQUAL(0, s_silences.count);

    /* A drive that never answers ends it. */
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = DISC, .slow_ms = 60000 };
    s_drive.timeouts = 0;
    TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, rip_until_it_ends(true));
    TEST_ASSERT_EQUAL(READER_SILENCES, s_drive.timeouts);
}

/* --- Cut short --- */

/* The card goes away before one of the steps that change what is where. The writes within a file
 * are in test_card_cuts, on a real file system. */
static unsigned s_steps, s_cut_before;
static bool step(void) {
    s_card.broken = s_card.broken || ++s_steps == s_cut_before;
    return !s_card.broken;
}
static DockFile *open_until_cut(void *context, const char *path, bool write) {
    return write && !step() ? NULL : PosixFiles(&s_card).open(context, path, write);
}
static DockFile *edit_until_cut(void *context, const char *path) {
    return step() ? PosixFiles(&s_card).edit(context, path) : NULL;
}
static bool make_folder_until_cut(void *context, const char *path) {
    return step() && PosixFiles(&s_card).make_folder(context, path);
}
static MoveResult move_until_cut(void *context, const char *from, const char *to) {
    return step() ? PosixFiles(&s_card).move(context, from, to) : MOVE_FAILED;
}
static void remove_until_cut(void *context, const char *path) {
    if (step()) PosixFiles(&s_card).remove(context, path);
}
static void remove_folder_until_cut(void *context, const char *path) {
    if (step()) PosixFiles(&s_card).remove_folder(context, path);
}

static RipResult rip_with_cut(bool again, unsigned cut) {
    s_steps = 0;
    s_cut_before = cut;
    s_host.files.open = open_until_cut;
    s_host.files.edit = edit_until_cut;
    s_host.files.make_folder = make_folder_until_cut;
    s_host.files.move = move_until_cut;
    s_host.files.remove = remove_until_cut;
    s_host.files.remove_folder = remove_folder_until_cut;
    RipResult result = rip(again);
    s_host.files = PosixFiles(&s_card);
    return result;
}

/* Every song of the disc is in exactly one place in /Music, and whole. */
static void check_library(const char *when, unsigned songs) {
    char command[1200], line[1024];
    unsigned found[4] = {0}, albums = 0;
    char folder[1024] = "";
    snprintf(command, sizeof(command), "cd %s && find Music -name '*.flac' | sort", s_card.root);
    FILE *list = popen(command, "r");
    TEST_ASSERT_NOT_NULL(list);
    while (fgets(line, sizeof(line), list)) {
        char path[1032];
        line[strcspn(line, "\n")] = '\0';
        snprintf(path, sizeof(path), "/%s", line);
        unsigned song = (unsigned)atoi(strrchr(path, '/') + 1) - 1u;
        TEST_ASSERT_LESS_THAN_MESSAGE(4, song, when);
        found[song]++;
        check_track(path, song);
        *strrchr(path, '/') = '\0';
        albums += strcmp(folder, path) != 0;
        strcpy(folder, path);
    }
    pclose(list);
    for (unsigned i = 0; i < 4; i++) TEST_ASSERT_EQUAL_MESSAGE(songs >> i & 1u, found[i], when);
    TEST_ASSERT_EQUAL_MESSAGE(songs ? 1 : 0, albums, when);
}

typedef enum { FIRST_COPY, SAME_NAMES, NEW_NAMES, LATE_SONG, WAITED, WITH_COVER, SITUATIONS } Situation;
static const char *const SITUATION[] = { "first copy", "same names", "new names", "late song", "waited for a song", "with a cover" };

static bool prepare(Situation situation) { /* true if the button is to be held */
    setUp();
    if (situation == FIRST_COPY) return false;
    if (situation == LATE_SONG) ruin(0, 1);
    TEST_ASSERT_EQUAL(situation == LATE_SONG ? RIP_PARTLY : RIP_DONE, rip(false));
    if (situation == WITH_COVER) in_the_way("/Music/Someone/Test Disc/cover.jpg");
    if (situation == NEW_NAMES || situation == WITH_COVER) rename_disc("New Disc", "Uno");
    if (situation == WAITED) {
        ruin(0, 1);
        TEST_ASSERT_EQUAL(RIP_OLD_KEPT, rip(true));
    }
    s_drive.scratches = 0;
    return situation != LATE_SONG && situation != WAITED;
}

/* `then` is the disc that goes in after that: this one, or another first, or this one with a scratch. */
static void cut_everywhere(unsigned then) {
    for (Situation situation = 0; situation < SITUATIONS; situation++) {
        unsigned cuts = 0;
        for (unsigned cut = 1;; cut++) {
            char when[80];
            bool held = prepare(situation);
            snprintf(when, sizeof(when), "%s, step %u", SITUATION[situation], cut);
            RipResult result = rip_with_cut(held, cut);
            if (!s_card.broken) {
                TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, result, when);
                break;
            }
            cuts++;
            if (result != RIP_DONE) TEST_ASSERT_EQUAL_MESSAGE(RIP_CARD_FAILED, result, when); /* else only tidying was left */
            s_card.broken = false;
            if (then == 1u) {
                other_disc(true);
                s_drive.cd_text = NULL;
                TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, rip(false), when);
                on_card("rm -r 'Music/Unknown Artist'");
                other_disc(false);
                s_drive.cd_text = s_text;
            }
            if (then == 2u) for (unsigned i = 0; i < 4; i++) ruin(i, i);
            result = rip(false);
            if (then == 2u) {
                TEST_ASSERT_TRUE_MESSAGE(result != RIP_CARD_FAILED && result != RIP_CARD_FULL, when);
                if (situation != FIRST_COPY) check_library(when, there("/Music/Someone/Test Disc/02 Two.flac") || situation != LATE_SONG ? 0xFu : 0xDu);
                s_drive.scratches = 0;
                result = rip(false);
            }
            TEST_ASSERT_TRUE_MESSAGE(result == RIP_DONE || result == RIP_ALREADY_THERE, when);
            check_library(when, 0xFu);
            TEST_ASSERT_EQUAL_MESSAGE(0, hidden(), when);
            TEST_ASSERT_EQUAL_MESSAGE(1, files_in("/Music/Someone"), when);
            char log[8192];
            read_log_of_disc(log);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(log, "\ncomplete\n"), when);
            TEST_ASSERT_NULL_MESSAGE(strstr(log, "\nmissing"), when);
            if (situation == WITH_COVER) {
                snprintf(when, sizeof(when), "%s/cover.jpg", strstr(log, "/Music/Someone/New Disc\n") ? "/Music/Someone/New Disc" : "/Music/Someone/Test Disc");
                still_in_the_way(when);
            }
        }
        TEST_ASSERT_GREATER_THAN(10, cuts);
    }
}
static void test_cut_anywhere(void) { cut_everywhere(0); }
static void test_cut_anywhere_and_another_disc_first(void) { cut_everywhere(1); }
static void test_cut_anywhere_and_the_disc_gets_dirty(void) { cut_everywhere(2); }

/* --- Trouble with the card --- */

static bool sync_empty_only(DockFile *file) {
    return s_host.files.size(file) == 0u;
}

static void test_failed_checkpoint_stops_the_copy(void) {
    s_host.files.sync = sync_empty_only;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(0, files_in("/Music"));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/Test Disc", 1);
}

static void test_a_failing_card(void) {
    unsigned failures = 0;
    for (uint32_t writes = 1;; writes += 13) {
        setUp();
        s_card.writes_left = writes;
        RipResult result = rip(false);
        if (result == RIP_DONE) break; /* it needed fewer than that */
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, result);
        failures++;
        s_card.broken = false;
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_finished("/Music/Someone/Test Disc", 1);
    }
    TEST_ASSERT_GREATER_THAN(10, failures);
}

static void test_a_drive_that_disappears(void) {
    s_drive.gone_after = 7000;
    TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, rip(false));
    s_drive.gone = false, s_drive.gone_after = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/Test Disc", 1);
}

/* One question or read that the card doesn't answer, counted from the start. */
static unsigned s_asked, s_no_answer;
static bool answers(void) { return ++s_asked != s_no_answer; }
static FileStatus look_or_not(void *context, const char *path) {
    return answers() ? PosixFiles(&s_card).look(context, path) : FILE_UNKNOWN;
}
static FileStatus list_or_not(void *context, const char *folder, unsigned index, char *name, size_t room) {
    return answers() ? PosixFiles(&s_card).list(context, folder, index, name, room) : FILE_UNKNOWN;
}
static FileRelation compare_or_not(void *context, const char *a, const char *b) {
    return answers() ? PosixFiles(&s_card).compare(context, a, b) : FILES_UNKNOWN;
}
static DockFile *open_or_not(void *context, const char *path, bool write) {
    return write || answers() ? PosixFiles(&s_card).open(context, path, write) : NULL;
}
static bool read_or_not(DockFile *file, void *data, size_t size, size_t *got) {
    return answers() && PosixFiles(&s_card).read(file, data, size, got);
}

static const char *const ANSWERS[SITUATIONS] = { "answers_first", "answers_same", "answers_new", "answers_late", "answers_waited", "answers_cover" };

/* That proves nothing about what is there, so nothing may get lost because of it, or be left twice. */
static void test_a_card_that_does_not_answer(void) {
    for (Situation situation = 0; situation < SITUATIONS; situation++) {
        if (strcmp(s_part, ANSWERS[situation]) != 0) continue;
        for (unsigned ask = 1;; ask++) {
            char when[80];
            bool held = prepare(situation);
            snprintf(when, sizeof(when), "%s, question %u", SITUATION[situation], ask);
            s_asked = 0, s_no_answer = ask;
            s_host.files.look = look_or_not;
            s_host.files.list = list_or_not;
            s_host.files.compare = compare_or_not;
            s_host.files.open = open_or_not;
            s_host.files.read = read_or_not;
            RipResult result = rip(held);
            s_host.files = PosixFiles(&s_card);
            if (s_asked < ask) {
                TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, result, when);
                TEST_ASSERT_GREATER_THAN(30, ask);
                break;
            }
            TEST_ASSERT_TRUE_MESSAGE(result == RIP_DONE || result == RIP_CARD_FAILED || result == RIP_ALREADY_THERE, when);
            if (situation != FIRST_COPY && files_in("/Music/Someone") == 1) check_library(when, there("/Music/Someone/Test Disc/02 Two.flac") || situation != LATE_SONG ? 0xFu : 0xDu);
            result = rip(false);
            TEST_ASSERT_TRUE_MESSAGE(result == RIP_DONE || result == RIP_ALREADY_THERE, when);
            check_library(when, 0xFu);
            if (situation == WITH_COVER && files_in("/Music/Someone") == 2) { /* a picture that couldn't be compared stays */
                TEST_ASSERT_EQUAL_MESSAGE(1, files_in("/Music/Someone/Test Disc"), when);
                still_in_the_way("/Music/Someone/Test Disc/cover.jpg");
                continue;
            }
            TEST_ASSERT_EQUAL_MESSAGE(1, files_in("/Music/Someone"), when);
            if (situation == WITH_COVER) still_in_the_way(there("/Music/Someone/New Disc") ? "/Music/Someone/New Disc/cover.jpg" : "/Music/Someone/Test Disc/cover.jpg");
            TEST_ASSERT_EQUAL_MESSAGE(0, hidden(), when);
        }
    }
}

static const char *s_read_only; /* the end of a path */
static bool is_read_only(const char *path) {
    size_t length = strlen(path), end = strlen(s_read_only);
    return length >= end && strcmp(path + length - end, s_read_only) == 0;
}
static void remove_or_not(void *context, const char *path) {
    if (!is_read_only(path)) PosixFiles(&s_card).remove(context, path);
}
static DockFile *write_or_not(void *context, const char *path, bool write) {
    return write && is_read_only(path) ? NULL : PosixFiles(&s_card).open(context, path, write);
}

/* An old song or a log that can't be changed. It never says "Done" then, but other discs don't have to wait. */
static void test_files_that_are_read_only(void) {
    for (unsigned log = 0; log < 2; log++) {
        char id[64];
        setUp();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        rename_disc("New Disc", "One");
        snprintf(id, sizeof(id), "%s.txt", s_ripper.ids.musicbrainz);
        s_read_only = log ? id : "Test Disc/02 Two.flac";
        for (unsigned attempt = 0; attempt < 2; attempt++) {
            s_host.files.remove = remove_or_not, s_host.files.open = write_or_not;
            uint32_t read = s_drive.sectors_read;
            TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(attempt == 0));
            if (attempt == 1) TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
            check_disc("/Music/Someone/New Disc");
            TEST_ASSERT_EQUAL(log ? 0 : 1, files_in("/Music/Someone/Test Disc"));
        }
        other_disc(true);
        rename_disc("Other", "One");
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_EQUAL(1, hidden());
        s_host.files.free_bytes = room_left;    /* nor may they push it off the card, now that it is half-way */
        s_full = 1;
        TEST_ASSERT_EQUAL(RIP_CARD_FULL, rip(true));
        TEST_ASSERT_EQUAL(1, hidden());
        other_disc(false);
        s_host.files = PosixFiles(&s_card); /* somebody saw to it */
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_finished("/Music/Someone/New Disc", 2);
    }
}

/* The new album is there, and one of its songs gets deleted before the old one is. Then the old song stays. */
static void test_a_new_song_that_goes_before_the_old_one(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    rename_disc("New Disc", "One");
    s_read_only = ".flac";
    s_host.files.remove = remove_or_not;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    on_card("rm 'Music/Someone/New Disc/02 Two.flac'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_track("/Music/Someone/Test Disc/02 Two.flac", 1);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/New Disc"); /* and the new one was read again */
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(0, hidden());
}

static DockFile *open_not_progress(void *context, const char *path, bool write) {
    return strstr(path, "progress.txt") && !write ? NULL : PosixFiles(&s_card).open(context, path, write);
}

/* A bad spot on the card where an unfinished copy says how far it got. Holding the button gets past that. */
static void test_progress_that_cannot_be_read(void) {
    stop_in_song(3, false);
    s_host.files.open = open_not_progress;
    for (unsigned i = 0; i < 2; i++) TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(1, hidden());
}

/* The new album has the old picture, and then somebody gives the old one another. */
static void test_a_cover_that_changes_meanwhile(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    in_the_way("/Music/Someone/Test Disc/cover.jpg");
    rename_disc("New Disc", "One");
    s_read_only = ".flac";
    s_host.files.remove = remove_or_not;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    s_host.files = PosixFiles(&s_card);
    still_in_the_way("/Music/Someone/New Disc/cover.jpg");
    on_card("printf another > 'Music/Someone/Test Disc/cover.jpg'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/New Disc");
    TEST_ASSERT_EQUAL(0, hidden());
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    on_card("grep -q '^another$' 'Music/Someone/Test Disc/cover.jpg'");
}

static DockFile *s_picture;
static DockFile *open_and_note(void *context, const char *path, bool write) {
    DockFile *file = PosixFiles(&s_card).open(context, path, write);
    if (strcmp(path, "/Music/Someone/Test Disc/cover.jpg") == 0) s_picture = file;
    else if (file == s_picture) s_picture = NULL; /* the same memory, for another file */
    return file;
}
static bool read_not_picture(DockFile *file, void *data, size_t size, size_t *got) {
    return PosixFiles(&s_card).read(file, data, size, got) && file != s_picture;
}

/* A bad spot in the picture. The new album does without, rather than with half of one. */
static void test_a_cover_that_cannot_be_read(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    in_the_way("/Music/Someone/Test Disc/cover.jpg");
    rename_disc("New Disc", "One");
    s_host.files.open = open_and_note, s_host.files.read = read_not_picture;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    s_host.files = PosixFiles(&s_card);
    check_finished("/Music/Someone/New Disc", 2);
    TEST_ASSERT_FALSE(there("/Music/Someone/New Disc/cover.jpg"));
    still_in_the_way("/Music/Someone/Test Disc/cover.jpg");
}

/* Somebody else has to decide what to do with that. The disc can be copied anyway. */
static void test_progress_that_makes_no_sense(void) {
    stop_in_song(3, false);
    on_card("printf 'track \\001\\n' | tee -a .nuno/copying/*/progress.txt > /dev/null && cp -R .nuno/copying/* before");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(1, hidden());
    on_card("diff -r before .nuno/copying/*");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(1, hidden());

    /* A ready copy with a damaged header may already share data with /Music. */
    setUp();
    s_host.files.move = no_move;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_host.files = PosixFiles(&s_card);
    on_card("sed -i.old '/^begin$/d' .nuno/copying/*/progress.txt && cp -R .nuno/copying/* before");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, hidden());
    on_card("diff -r before .nuno/copying/*");
}

/* If the card gets full, the last line can be cut off. The next one must not end up behind it. */
static void test_half_a_line_of_progress(void) {
    static const char *const ends[] = { "track 3 sectors 32", "to /Music/Some", "ready -01.0", "\n", "nonsense" };
    for (unsigned i = 0; i < 5; i++) {
        char command[128];
        setUp();
        stop_in_song(3, false);
        snprintf(command, sizeof(command), "printf '%s' | tee -a .nuno/copying/*/progress.txt > /dev/null", ends[i]);
        on_card(command);
        stop_in_song(4, false);
        uint32_t read = s_drive.sectors_read;
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_LESS_THAN(7500, s_drive.sectors_read - read);
        check_finished("/Music/Someone/Test Disc", 1);
    }
}

static bool stop_at_destination(DockFile *file, const void *data, size_t size) {
    if (size >= 3u && memcmp(data, "to ", 3u) == 0) return false;
    return PosixFiles(&s_card).write(file, data, size);
}

/* A second cut just as the dock retries a destination must not make a partial one count. */
static void test_two_cuts_in_the_destination(void) {
    s_host.files.move = no_move;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    on_card("sed -i.old '/^to /d' .nuno/copying/*/progress.txt && "
            "printf 'to /Music/Some' | tee -a .nuno/copying/*/progress.txt > /dev/null");
    s_host.files = PosixFiles(&s_card);
    s_host.files.write = stop_at_destination;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_FALSE(there("/Music/Some"));
    check_finished("/Music/Someone/Test Disc", 1);
}

/* Without its lines nothing says which files are ours. They stay, and so does the music. */
static void test_a_damaged_log(void) {
    static const char *const damage[] = { "sed -i.old '/^track 2 /d' .nuno/rips/*.txt", "sed -i.old '/^complete/d' .nuno/rips/*.txt",
                                          "printf 'bad \\001\\n' | tee -a .nuno/rips/*.txt > /dev/null",
                                          "sed -i.old '/^folder /d' .nuno/rips/*.txt",
                                          "printf garbage > \"$(echo .nuno/rips/*.txt)\"", "rm .nuno/rips/*.txt" };
    for (unsigned i = 0; i < sizeof(damage) / sizeof(damage[0]); i++) {
        setUp();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        on_card(damage[i]);
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
        TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
        check_disc("/Music/Someone/Test Disc");
        check_disc("/Music/Someone/Test Disc (2)");
        TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* that one is ours, and the log says so */
        check_disc("/Music/Someone/Test Disc");
        check_finished("/Music/Someone/Test Disc (3)", 2);
    }
}

/* --- What other people put there --- */

/* The same album from another player, where its owner gave the songs other titles. */
static void make_theirs(void) {
    char command[1200];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    for (unsigned i = 0; i < 4; i++) {
        static const char *const names[] = { "01 One", "02 Two", "03 Three", "04 Four" };
        char path[128];
        snprintf(path, sizeof(path), "/Music/Someone/Test Disc/%s.flac", names[i]);
        edit_file(path, "ALBUMARTIST=Someone", "ALBUMARTIST=Anybody");
    }
    snprintf(command, sizeof(command), "rm -rf theirs_%s && mv '%s/Music/Someone/Test Disc' theirs_%s", s_part, s_card.root, s_part);
    run_shell(command);
    setUp();
}

static void add_theirs(const char *folder, const char *songs) {
    char command[1200];
    snprintf(command, sizeof(command), "mkdir -p '%s/Music/Someone/%s' && cp theirs_%s/%s '%s/Music/Someone/%s'",
             s_card.root, folder, s_part, songs, s_card.root, folder);
    run_shell(command);
}

static void check_theirs(const char *folder, const char *songs) {
    char command[1200];
    snprintf(command, sizeof(command), "for f in theirs_%s/%s; do cmp \"$f\" \"%s/Music/Someone/%s/$(basename \"$f\")\" || exit 1; done",
             s_part, songs, s_card.root, folder);
    run_shell(command);
}

static void test_the_album_is_copied_over_a_stopped_copy(void) {
    make_theirs();
    for (unsigned song = 1; song <= 4; song++) {
        setUp();
        stop_in_song(song, false);
        add_theirs("Test Disc", "*");
        if (song == 2) rename_disc("New Disc", "One"); /* it went by the names of the copy */
        uint32_t read = s_drive.sectors_read;
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
        TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
        TEST_ASSERT_EQUAL(0, hidden());
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        rename_disc("Test Disc", "One");
        TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
        check_finished("/Music/Someone/Test Disc (2)", 2);
        check_theirs("Test Disc", "*");
    }
    /* Whoever held the button wants a copy of their own. */
    setUp();
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    rename_disc("New Disc", "One");
    stop_in_song(2, true);
    add_theirs("New Disc", "*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("New Disc", "*");
    check_finished("/Music/Someone/New Disc (2)", 2);
}

static void test_an_album_that_was_there_first(void) {
    make_theirs();
    add_theirs("Test Disc", "*");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(0, s_drive.sectors_read);
    /* It can be in a numbered folder, */
    setUp();
    in_the_way("/Music/Someone/Test Disc/01 One.flac");
    add_theirs("Test Disc (2)", "*");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    /* Earlier copies can have been removed since the folder was numbered. */
    setUp();
    add_theirs("Test Disc (3)", "*");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(0, s_drive.sectors_read);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    /* but it has to be all of it, */
    setUp();
    add_theirs("Test Disc", "0[123]*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/Test Disc (2)", 2);
    check_theirs("Test Disc", "0[123]*");
    /* and this disc. */
    setUp();
    add_theirs("Test Disc", "*");
    other_disc(true);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc (2)"));
    check_theirs("Test Disc", "*");
}

static void test_songs_that_somebody_added(void) {
    make_theirs();
    ruin(0, 1), ruin(1, 2);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    add_theirs("Test Disc", "02*");
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL_STRING("Song 3 can't be read.", s_last.message);
    s_stop_in = 3, s_host.report = report_until; /* while it tries that one */
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(false));
    s_host.report = report;
    add_theirs("Test Disc", "03*");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(0, hidden());
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_theirs("Test Disc", "0[23]*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* that replaces ours, and only ours */
    check_theirs("Test Disc", "0[23]*");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone/Test Disc"));
    check_finished("/Music/Someone/Test Disc (2)", 2);
}

static MoveResult move_before_four(void *context, const char *from, const char *to) {
    return strstr(to, "04 Four.flac") ? MOVE_FAILED : PosixFiles(&s_card).move(context, from, to);
}

/* While the dock waits to add three songs, somebody supplies the first of them.
 * A cut after the next song has moved must not make it lose track of that move. */
static void test_supplied_song_during_a_late_copy(void) {
    make_theirs();
    ruin(0, 1), ruin(1, 2), ruin(2, 3);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    s_drive.scratches = 0;
    stop_in_song(4, false);
    add_theirs("Test Disc", "02*");
    in_the_way("/Music/Someone/Test Disc/03 Three.flac");
    s_host.files.move = move_before_four;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_host.files = PosixFiles(&s_card);
    check_track("/Music/Someone/Test Disc (2)/03 Three.flac", 2);
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
    check_track("/Music/Someone/Test Disc/04 Four.flac", 3);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    check_theirs("Test Disc", "02*");
    still_in_the_way("/Music/Someone/Test Disc/03 Three.flac");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone/Test Disc"));
    check_finished("/Music/Someone/Test Disc (3)", 2);
}

/* Something else has the name that a late song should get. */
static void test_a_late_song_whose_name_is_taken(void) {
    ruin(0, 1), ruin(1, 2);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    still_in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    check_track("/Music/Someone/Test Disc (2)/02 Two.flac", 1);
    check_track("/Music/Someone/Test Disc/03 Three.flac", 2);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc (2)"));
    TEST_ASSERT_EQUAL(0, hidden());
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* all of it goes to one place then */
    still_in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    check_finished("/Music/Someone/Test Disc (3)", 2);
}

/* The name was free when the progress noted it. */
static MoveResult move_too_late(void *context, const char *from, const char *to) {
    char path[PATH_ROOM + 16];
    snprintf(path, sizeof(path), "%s/x", to);
    if (strcmp(to, "/Music/Someone/Test Disc") == 0) in_the_way(path);
    return PosixFiles(&s_card).move(context, from, to);
}

static void test_a_folder_that_somebody_took(void) {
    in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    still_in_the_way("/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    check_finished("/Music/Someone/Test Disc (2)", 2);

    setUp();
    s_host.files.move = move_too_late;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_host.files = PosixFiles(&s_card);
    still_in_the_way("/Music/Someone/Test Disc/x");
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    check_finished("/Music/Someone/Test Disc (2)", 2);

    /* A file can have it too, and a folder with nothing in it is as good as none. */
    setUp();
    in_the_way("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    still_in_the_way("/Music/Someone/Test Disc");
    check_finished("/Music/Someone/Test Disc (2)", 2);
    setUp();
    on_card("mkdir -p 'Music/Someone/Test Disc'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_finished("/Music/Someone/Test Disc", 1);
}

static void test_no_free_folder(void) {
    on_card("mkdir -p 'Music/Someone/Test Disc' && printf original > 'Music/Someone/Test Disc/04 Four.flac' && "
            "for i in $(seq 2 99); do cp -R 'Music/Someone/Test Disc' \"Music/Someone/Test Disc ($i)\"; done");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(99, files_in("/Music/Someone"));
    on_card("rm -r 'Music/Someone/Test Disc (40)'");
    uint32_t read = s_drive.sectors_read;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false)); /* it was all there, in the hidden folder */
    TEST_ASSERT_EQUAL(read, s_drive.sectors_read);
    check_finished("/Music/Someone/Test Disc (40)", 99);
    still_in_the_way("/Music/Someone/Test Disc (39)/04 Four.flac");
}

/* A fresh copy removes the songs it replaces, by their sound. Whatever else has their names stays. */
static void test_whose_song_it_is(void) {
    static const char two[] = "/Music/Someone/Test Disc/02 Two.flac";
    for (unsigned what = 0; what < 5; what++) {
        setUp();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        if (what == 0) in_the_way(two);
        if (what == 1) on_card("cp 'Music/Someone/Test Disc/03 Three.flac' 'Music/Someone/Test Disc/02 Two.flac'");
        if (what == 2) edit_file(two, "TITLE=Two", "TITLE=2nd");
        if (what == 3) edit_file(two, "MUSICBRAINZ_DISCID=", "MUSICBRAINZ_GONE__=");
        if (what == 4) edit_file(two, "ALBUMARTIST=Someone", "ALBUMARTIST=Anybody");
        uint32_t before = crc_of_file(two);
        bool ours = what >= 2;
        if (ours) TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
        TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
        if (ours) {
            check_finished("/Music/Someone/Test Disc (2)", 1);
        } else {
            TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(two));
            TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
            check_finished("/Music/Someone/Test Disc (2)", 2);
        }
    }
}

static void test_the_cover_goes_along(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    in_the_way("/Music/Someone/Test Disc/folder.jpg"); /* as the desktop program does it */
    rename_disc("New Disc", "One");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    still_in_the_way("/Music/Someone/New Disc/folder.jpg");
    TEST_ASSERT_EQUAL(5, files_in("/Music/Someone/New Disc"));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/New Disc");
    /* Next to something else, the old one has not been left over. */
    in_the_way("/Music/Someone/New Disc/notes.txt");
    rename_disc("Test Disc", "One");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    still_in_the_way("/Music/Someone/New Disc/notes.txt");
    still_in_the_way("/Music/Someone/New Disc/folder.jpg");
    still_in_the_way("/Music/Someone/Test Disc/folder.jpg");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone/New Disc"));
    check_disc("/Music/Someone/Test Disc");
}

static void test_a_tracks_number_may_be_written_in_many_ways(void) {
    static const struct { const char *number, *disc; bool ours; } files[] = {
        { "TRACKNUMBER=2", NULL, true }, { "TRACKNUMBER=02", NULL, true }, { "TRACKNUMBER=2/12", NULL, true },
        { "TRACKNUMBER=02 / 12", NULL, true }, { "tracknumber=002", NULL, true }, { "TrackNumber= 2 ", NULL, true },
        { "TRACKNUMBER=2", "musicbrainz_discid=THEDISC", true },
        { "TRACKNUMBER=3", NULL, false }, { "TRACKNUMBER=12", NULL, false }, { "TRACKNUMBER=20", NULL, false },
        { "TRACKNUMBER=1/2", NULL, false }, { "TRACKNUMBER=2a", NULL, false }, { "TRACKNUMBER=-2", NULL, false },
        { "TRACKNUMBER=+2", NULL, false }, { "TRACKNUMBER=", NULL, false }, { "TRACKNUMBERS=2", NULL, false },
        { "TRACKNUMBER=4294967298", NULL, false }, { "COMMENT=TRACKNUMBER=2", NULL, false },
        { "TRACKNUMBER=2", "MUSICBRAINZ_DISCID=OTHERID", false }, { "TRACKNUMBER=2", "MUSICBRAINZ_DISCID=thedisc", false },
        { "TRACKNUMBER=2", "MUSICBRAINZ_DISCID=THEDISC2", false }, { "TRACKNUMBER=2", "TITLE=THEDISC", false },
    };
    const DockFiles *io = &s_host.files;
    for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        const char *lines[] = { "TITLE=x", files[i].disc ? files[i].disc : "MUSICBRAINZ_DISCID=THEDISC", files[i].number };
        uint8_t data[256] = "fLaC";
        size_t n = 8;
        n += 4; /* no vendor */
        data[n] = 3, n += 4;
        for (unsigned k = 0; k < 3; k++) {
            size_t size = strlen(lines[k]);
            data[n] = (uint8_t)size, n += 4;
            memcpy(data + n, lines[k], size), n += size;
        }
        data[4] = 0x84, data[7] = (uint8_t)(n - 8u);
        DockFile *file = io->open(io->context, "/a.flac", true);
        TEST_ASSERT_TRUE(file && io->write(file, data, n) && io->close(file));
        TEST_ASSERT_EQUAL_MESSAGE(files[i].ours ? TRACK_MATCH : TRACK_OTHER, FlacWriter_CheckTrack(io, "/a.flac", "THEDISC", 2u), files[i].disc ? files[i].disc : files[i].number);
    }
}

/* In parts, so that they can run side by side. */
int main(int count, char **arguments) {
    s_part = count > 1 ? arguments[1] : s_part;
    s_pcm = make_pcm(DISC);
    s_seen = malloc(READER_WINDOW * 4u);
    if (strncmp(s_part, "cut", 3) == 0 || strncmp(s_part, "answers", 7) == 0) use_short_discs();
    UNITY_BEGIN();
    if (strcmp(s_part, "all") == 0) {
        RUN_TEST(test_a_disc_from_start_to_finish);
        RUN_TEST(test_the_same_disc_again);
        RUN_TEST(test_names_given_by_a_person);
        RUN_TEST(test_damage);
        RUN_TEST(test_a_drive_that_refuses_read_cd);
        RUN_TEST(test_long_table_of_contents);
        RUN_TEST(test_other_discs);
        RUN_TEST(test_two_discs_with_the_same_name);
        RUN_TEST(test_a_set_of_discs);
        RUN_TEST(test_settings);
    } else if (strcmp(s_part, "stopped") == 0) {
        RUN_TEST(test_carrying_on_after_an_interruption);
        RUN_TEST(test_songs_are_not_copied_twice);
        RUN_TEST(test_the_button_was_held);
        RUN_TEST(test_a_stopped_disc_and_others);
        RUN_TEST(test_the_names_of_a_stopped_copy);
        RUN_TEST(test_strange_names);
        RUN_TEST(test_a_hidden_song_that_is_not_what_it_was);
        RUN_TEST(test_things_in_the_hidden_folder);
        RUN_TEST(test_a_song_that_goes_before_the_move);
        RUN_TEST(test_a_second_cut_before_tagging_a_replacement);
        RUN_TEST(test_too_little_room);
        RUN_TEST(test_room_to_retry_a_half_written_song);
        RUN_TEST(test_unfinished_copies_make_room);
    } else if (strcmp(s_part, "unread") == 0) {
        RUN_TEST(test_a_lost_song_does_not_hold_up_the_others);
        RUN_TEST(test_a_fresh_copy_that_lacks_a_song_waits);
        RUN_TEST(test_nothing_can_be_read);
        RUN_TEST(test_a_late_song_gets_the_names_of_its_album);
        RUN_TEST(test_a_late_song_that_is_renamed_half_way);
        RUN_TEST(test_a_late_song_in_another_folder);
        RUN_TEST(test_what_is_known_about_a_missing_song);
        RUN_TEST(test_which_songs_are_missing);
        RUN_TEST(test_a_drive_that_falls_silent);
    } else if (strcmp(s_part, "cut") == 0) {
        RUN_TEST(test_cut_anywhere);
    } else if (strcmp(s_part, "cut_other") == 0) {
        RUN_TEST(test_cut_anywhere_and_another_disc_first);
    } else if (strcmp(s_part, "cut_dirty") == 0) {
        RUN_TEST(test_cut_anywhere_and_the_disc_gets_dirty);
    } else if (strncmp(s_part, "answers", 7) == 0) {
        RUN_TEST(test_a_card_that_does_not_answer);
    } else if (strcmp(s_part, "faults") == 0) {
        RUN_TEST(test_failed_checkpoint_stops_the_copy);
        RUN_TEST(test_a_failing_card);
        RUN_TEST(test_a_drive_that_disappears);
        RUN_TEST(test_files_that_are_read_only);
        RUN_TEST(test_a_new_song_that_goes_before_the_old_one);
        RUN_TEST(test_progress_that_cannot_be_read);
        RUN_TEST(test_a_cover_that_changes_meanwhile);
        RUN_TEST(test_a_cover_that_cannot_be_read);
        RUN_TEST(test_progress_that_makes_no_sense);
        RUN_TEST(test_half_a_line_of_progress);
        RUN_TEST(test_two_cuts_in_the_destination);
        RUN_TEST(test_a_damaged_log);
    } else if (strcmp(s_part, "theirs") == 0) {
        RUN_TEST(test_the_album_is_copied_over_a_stopped_copy);
        RUN_TEST(test_an_album_that_was_there_first);
        RUN_TEST(test_songs_that_somebody_added);
        RUN_TEST(test_supplied_song_during_a_late_copy);
        RUN_TEST(test_a_late_song_whose_name_is_taken);
        RUN_TEST(test_a_folder_that_somebody_took);
        RUN_TEST(test_no_free_folder);
        RUN_TEST(test_whose_song_it_is);
        RUN_TEST(test_the_cover_goes_along);
        RUN_TEST(test_a_tracks_number_may_be_written_in_many_ways);
    } else {
        TEST_FAIL_MESSAGE("There is no such part");
    }
    int result = UNITY_END();
    free(s_pcm), free(s_seen);
    return result;
}
