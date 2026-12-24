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
static const char *s_part = "all"; /* they run side by side, each with a card of its own */
static ReaderSilences s_silences;
static const char *s_put_in_the_way; /* while the first song is copied */

static void run_shell(const char *command) { TEST_ASSERT_EQUAL(0, system(command)); }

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

/* All of a track. With the drive's offset its first raw sector belongs to the one before too. */
static void ruin(unsigned scratch, unsigned track) {
    uint32_t first = START[track] + (track > 0u);
    s_drive.scratches = scratch + 1u;
    s_drive.scratch[scratch] = (Scratch){ .first = first, .count = START[track + 1] - first, .unreadable = true };
}

static void test_a_wholly_lost_track_does_not_replace_good_audio(void) {
    char before[8192], after[8192];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    read_log_of_disc(before);
    uint32_t first = crc_of_file("/Music/Someone/Test Disc/01 One.flac");
    /* The drive answers, but reports a medium error for every sector of track 1. */
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_EQUAL(RIP_STAGE_DONE, s_last.stage);
    TEST_ASSERT_EQUAL(1, s_last.unread);
    TEST_ASSERT_EQUAL_STRING("Song 1 can't be read. Old copy kept.", s_last.message);
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL_HEX32(first, crc_of_file("/Music/Someone/Test Disc/01 One.flac"));
    TEST_ASSERT_TRUE(s_ripper.reader.c2); /* learned from another song */
    read_log_of_disc(after);
    TEST_ASSERT_EQUAL_STRING(before, after); /* with the first copy's figures for song 1 */
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_EQUAL(0, s_last.doubtful);
    TEST_ASSERT_EQUAL(0, s_last.unread);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
}

/* What was wrong with the earlier copy is still wrong with it. */
static void test_an_earlier_copy_keeps_its_doubts(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 1000, .count = 5, .unreadable = true };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(6, s_last.doubtful);
    char before[8192], after[8192];
    read_log_of_disc(before);
    TEST_ASSERT_NOT_NULL(strstr(before, "\nspot 1 "));
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_EQUAL(6, s_last.doubtful);
    read_log_of_disc(after);
    TEST_ASSERT_EQUAL_STRING(before, after);
}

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
    check_disc("/Music/Someone/Test Disc");
    read_log_of_disc(log);
    TEST_ASSERT_NULL(strstr(log, "\nmissing "));
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));

    /* The album is as loud as if it had been copied in one go. */
    Heard late = listen("/Music/Someone/Test Disc/03 Three.flac"), early = listen("/Music/Someone/Test Disc/01 One.flac");
    char gain[2][40];
    TEST_ASSERT_EQUAL(1, sscanf(strstr(late.tags, "REPLAYGAIN_ALBUM_GAIN="), "%39[^\n]", gain[0]));
    TEST_ASSERT_EQUAL(1, sscanf(strstr(early.tags, "REPLAYGAIN_ALBUM_GAIN="), "%39[^\n]", gain[1]));
    TEST_ASSERT_EQUAL_STRING(gain[0], gain[1]);
    free(late.pcm), free(early.pcm);
}

static void test_nothing_can_be_read(void) {
    char before[8192], after[8192];
    for (unsigned i = 0; i < 4; i++) ruin(i, i);
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(false));
    TEST_ASSERT_EQUAL_STRING("Can't read this disc", s_last.message);
    TEST_ASSERT_EQUAL(0, files_in("/Music")); /* no empty folders */
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    read_log_of_disc(before);
    /* The same with a copy there, and the disc's names have changed since. */
    static const char *const other[] = { "Uno", "Dos", "Tres", "Cuatro" };
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Disco", "Alguien", other, NULL, 4);
    /* The drive drops out before any new song has been saved. */
    ruin(0, 0);
    s_drive.scratch[1] = (Scratch){ .first = 2600, .count = 60, .slow_ms = 2000 };
    s_drive.scratches = 2;
    s_host.silences = &s_silences;
    TEST_ASSERT_EQUAL(RIP_DRIVE_GONE, rip(true));
    TEST_ASSERT_TRUE(s_ripper.track[0].unread);
    s_drive.gone = false;
    for (unsigned i = 0; i < 4; i++) ruin(i, i);
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(true));
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    read_log_of_disc(after);
    TEST_ASSERT_EQUAL_STRING(before, after);
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(1, files_in("/Music"));
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

static void test_a_late_song_gets_the_names_of_its_album(void) {
    for (unsigned stopped = 0; stopped < 2; stopped++) {
        setUp();
        ruin(0, 2);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        /* The desktop program gives it other names than the disc has. */
        run_shell("cd card_unread && mkdir -p Music/Me && mv 'Music/Someone/Test Disc' 'Music/Me/My Disc' && "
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
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }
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
        run_shell("rm -rf card_unread/Music card_unread/.nuno");
        s_drive.scratches = 1;
        s_drive.scratch[0] = (Scratch){ .first = lost[i].first * 1000u, .count = lost[i].count * 1000u, .unreadable = true };
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL_STRING(lost[i].says, s_last.message);
        TEST_ASSERT_EQUAL(lost[i].count, s_last.unread);
        TEST_ASSERT_EQUAL(9u - lost[i].count, files_in(s_ripper.folder));
    }
    /* All that is left out was there before. */
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 4000, .count = 2000, .unreadable = true };
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_EQUAL_STRING("2 songs can't be read. Old copies kept.", s_last.message);
    s_drive.scratch[0].count = 3000;
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_EQUAL_STRING("3 songs can't be read. Old copies kept.", s_last.message);
    s_drive.scratch[0].count = 2000;
    run_shell("rm card_unread/Music/*/*/05*");
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false)); /* the log says it is there, but it isn't */
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    TEST_ASSERT_EQUAL_STRING("2 songs can't be read. Old copy kept.", s_last.message);
}

/* As the dock does it when the drive stops answering, without the USB around it. */
static RipResult rip_until_it_ends(bool again) {
    s_host.silences = &s_silences;
    RipResult result;
    while ((result = rip(again)) == RIP_DRIVE_GONE && s_silences.count < READER_SILENCES) {
        s_drive.gone = false;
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
     * earlier copy of it stays. */
    s_drive.scratch[0] = (Scratch){ .first = 2850, .count = 3000, .slow_ms = 60000 };
    s_drive.timeouts = 0;
    memset(&s_silences, 0, sizeof(s_silences));
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip_until_it_ends(true));
    TEST_ASSERT_EQUAL(READER_PATIENCE + 1u, s_drive.timeouts); /* once while it was at another song */
    TEST_ASSERT_EQUAL_STRING("Song 3 can't be read. Old copy kept.", s_last.message);
    check_disc("/Music/Someone/Test Disc");

    /* What is known about one disc says nothing about another. */
    static const uint32_t other[] = { 0, 2600, 2800, 6000, DISC };
    memcpy(s_drive.start, other, sizeof(other));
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

static void test_a_restart_remembers_a_song_kept_from_before(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    ruin(0, 1);
    s_drive.scratch[1] = (Scratch){ .first = 6500, .count = 60, .slow_ms = 2000 };
    s_drive.scratches = 2;
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip_until_it_ends(true));
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
    TEST_ASSERT_EQUAL(1, s_last.unread);
    TEST_ASSERT_EQUAL_STRING("Song 2 can't be read. Old copy kept.", s_last.message);
    check_disc("/Music/Someone/Test Disc");
    char log[8192];
    read_log_of_disc(log);
    TEST_ASSERT_NULL(strstr(log, "\nkept ")); /* only until this attempt finishes */
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

static void protect_song_two(void *context, const char *path) {
    if (strcmp(path, "/Music/Someone/Test Disc/02 Two.flac") != 0) {
        PosixFiles(&s_card).remove(context, path);
    }
}

static void test_a_fresh_song_waits_for_its_original_to_be_removed(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    char log[8192];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", titles, NULL, 4);
    s_host.files.remove = protect_song_two;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false)); /* still read-only */
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL(strstr(log, "\nmoved 2 file /Music/Someone/Test Disc/02 Two.flac\n"));
    TEST_ASSERT_NULL(strstr(log, "\ncomplete\n"));
    check_track("/Music/Someone/Test Disc/02 Two.flac", 1);
    check_track("/Music/Someone/New Disc/02 Two.flac", 1);
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/New Disc");
    read_log_of_disc(log);
    TEST_ASSERT_NULL(strstr(log, "\nmoved "));
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

static void test_a_retained_song_can_finish_moving_after_a_card_error(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", titles, NULL, 4);
    ruin(0, 1);
    s_host.files.remove = protect_song_two;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    check_track("/Music/Someone/Test Disc/02 Two.flac", 1);
    TEST_ASSERT_EQUAL(3, files_in("/Music/Someone/New Disc"));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL(0, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/New Disc");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

/* The card goes away before one of the steps that change what is where. */
static unsigned s_steps, s_cut_before;
static bool step(void) {
    s_card.broken = s_card.broken || ++s_steps == s_cut_before;
    return !s_card.broken;
}
static bool rename_until_cut(void *context, const char *from, const char *to, bool replace) {
    return step() && PosixFiles(&s_card).rename(context, from, to, replace);
}
static void remove_until_cut(void *context, const char *path) {
    if (step()) PosixFiles(&s_card).remove(context, path);
}
static void remove_folder_until_cut(void *context, const char *path) {
    if (step()) PosixFiles(&s_card).remove_folder(context, path);
}

static void test_old_folders_that_are_now_files_survive_cleanup(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", titles, NULL, 4);
    s_steps = 0;
    s_cut_before = 4; /* the log says "moved 1", but the old copy is still there */
    s_host.files.rename = rename_until_cut;
    s_host.files.remove = remove_until_cut;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    s_card.broken = false;
    s_host.files = PosixFiles(&s_card);
    char log[8192], contents[32];
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL(strstr(log, "\nmoved 1 file /Music/Someone/Test Disc/01 One.flac\n"));
    run_shell("cd card_unread && mv 'Music/Someone/Test Disc' backup && printf unrelated > 'Music/Someone/Test Disc'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    slurp("/Music/Someone/Test Disc", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("unrelated", contents);
    check_disc("/Music/Someone/New Disc");
}

/* Wherever a forced copy with new names is cut short, no song is lost, and once it has
 * gone on, each is there once and all in one folder. */
static void cut_short_anywhere(bool all_readable) {
    const RipResult expected = all_readable ? RIP_DONE : RIP_PARTLY;
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    unsigned cuts = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    char again[200];
    snprintf(again, sizeof(again), "rm -rf %s_before && mv %s %s_before", s_card.root, s_card.root, s_card.root);
    run_shell(again);
    snprintf(again, sizeof(again), "rmdir %s && cp -R %s_before %s", s_card.root, s_card.root, s_card.root);
    for (s_cut_before = 1;; s_cut_before++) {
        char why[32];
        setUp();
        run_shell(again);
        s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", titles, NULL, 4);
        if (!all_readable) {
            ruin(0, 1); /* the old copy of this one has to come along */
        }
        s_steps = 0;
        s_host.files.rename = rename_until_cut;
        s_host.files.remove = remove_until_cut;
        s_host.files.remove_folder = remove_folder_until_cut;
        RipResult result = rip(true);
        if (!s_card.broken) {
            TEST_ASSERT_EQUAL(expected, result);
            break;
        }
        cuts++;
        snprintf(why, sizeof(why), "cut before step %u", s_cut_before);
        TEST_ASSERT_EQUAL_MESSAGE(RIP_CARD_FAILED, result, why);
        TEST_ASSERT_GREATER_OR_EQUAL_MESSAGE(4, files_in("/Music/Someone/Test Disc") + files_in("/Music/Someone/New Disc"), why);

        s_card.broken = false;
        s_host.files = PosixFiles(&s_card);
        /* Without even a log of its own, it never began. */
        const bool begun = s_cut_before > 1u;
        const char *folder = begun ? "/Music/Someone/New Disc" : "/Music/Someone/Test Disc";
        TEST_ASSERT_EQUAL_MESSAGE(begun ? expected : RIP_ALREADY_THERE, rip(false), why);
        TEST_ASSERT_EQUAL_MESSAGE(4, files_in(folder), why);
        TEST_ASSERT_EQUAL_MESSAGE(1, files_in("/Music/Someone"), why);
        check_disc(folder);
    }
    TEST_ASSERT_GREATER_THAN(15, cuts);
}
static void test_cut_short_anywhere(void) { cut_short_anywhere(true); }
static void test_cut_short_anywhere_with_a_kept_song(void) { cut_short_anywhere(false); }

/* Somebody has put a copy of the same album where the new one would go. The log knows
 * nothing about it, so it is not ours to replace, not even after a restart. */
static void test_somebodys_own_copy_is_left_alone(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    run_shell("rm -rf own_copy && cd card_unread/Music/Someone && cp -R 'Test Disc' 'New Disc' && cp -R 'Test Disc' ../../../own_copy");
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", titles, NULL, 4);
    s_steps = 0;
    s_cut_before = 3; /* the first song is there, but the log doesn't say so yet */
    s_host.files.rename = rename_until_cut;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/New Disc (2)"));
    s_card.broken = false;
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    run_shell("diff -r own_copy 'card_unread/Music/Someone/New Disc'");
    check_disc("/Music/Someone/New Disc (2)");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
}

/* Only the first song has reached the new folder when the card goes away.
 * The next rename would have recorded it in the log. */
static bool cut_after_first_install(void *context, const char *from, const char *to, bool replace) {
    if (!rename_until_cut(context, from, to, replace)) return false;
    if (strcmp(to, "/Music/Someone/New Disc/01 One.flac") == 0) s_cut_before = s_steps + 1u;
    return true;
}

static void names_during_cut(const char *album, const char *first) {
    const char *const titles[] = { first, "Two", "Three", "Four" };
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), album, "Someone", titles, NULL, 4);
}

static void interrupt_after_first_install(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    names_during_cut("New Disc", "One");
    s_steps = s_cut_before = 0;
    s_host.files.rename = cut_after_first_install;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    TEST_ASSERT_TRUE(s_card.broken);
    s_card.broken = false;
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/New Disc"));
    check_track("/Music/Someone/New Disc/01 One.flac", 0);
}

static void check_blocked_after_first_install(void) {
    const char *first = "/Music/Someone/New Disc/01 One.flac";
    uint32_t before = crc_of_file(first);
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(first));
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
    check_disc("/Music/Someone/Test Disc");
}

static void finish_after_first_install(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/New Disc"));
    check_disc("/Music/Someone/New Disc");
}

/* Song four cannot have got there before the log of song one. Even a copy
 * of the same song with somebody's own edits belongs to them. */
static void test_a_later_song_appears_during_the_cut(void) {
    static const char path[] = "/Music/Someone/New Disc/04 Four.flac";
    interrupt_after_first_install();
    run_shell("cd card_unread/Music/Someone && cp 'Test Disc/04 Four.flac' 'New Disc/04 Four.flac'");
    edit_file(path, "TITLE=Four", "TITLE=Mine");
    TEST_ASSERT_TRUE(FlacWriter_IsTrack(&s_host.files, path, s_ripper.ids.musicbrainz, 4));
    uint32_t before = crc_of_file(path);
    check_blocked_after_first_install();
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(path));
    TEST_ASSERT_EQUAL(0, unlink("card_unread/Music/Someone/New Disc/04 Four.flac"));
    finish_after_first_install();
}

static void test_a_collision_during_the_cut_cannot_split_the_album(void) {
    char contents[32];
    interrupt_after_first_install();
    run_shell("printf original > 'card_unread/Music/Someone/New Disc/02 Two.flac'");
    check_blocked_after_first_install();
    slurp("/Music/Someone/New Disc/02 Two.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
    TEST_ASSERT_EQUAL(0, unlink("card_unread/Music/Someone/New Disc/02 Two.flac"));
    finish_after_first_install();
}

static void test_new_names_during_the_cut_cannot_strand_the_first_song(void) {
    interrupt_after_first_install();
    names_during_cut("Other Disc", "Uno");
    finish_after_first_install();
    TEST_ASSERT_EQUAL_STRING("New Disc", s_last.album);
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

static void test_an_older_into_record_can_resume_the_first_song(void) {
    interrupt_after_first_install();
    run_shell("sed -i.old -E '/^(pending|target) /d' card_unread/.nuno/rips/*.txt");
    finish_after_first_install();
}

/* Somebody presses the button before the first song is saved. */
static void stop_in_the_first_song(bool again) {
    s_stop_at = 6;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(again));
    TEST_ASSERT_EQUAL(RIP_STAGE_FAILED, s_last.stage);
    s_stop_at = 0;
}

static void other_disc(bool other) {
    static const uint32_t start[] = { 0, 2000, 2800, 6000, DISC };
    memcpy(s_drive.start, other ? start : START, sizeof(start));
}

/* Meanwhile the other disc of the set, with the same names, has taken the folder. */
static void test_another_disc_takes_the_folder_of_a_stopped_one(void) {
    for (unsigned forced = 0; forced < 2; forced++) {
        const char *folder = forced ? "/Music/Someone/New Disc" : "/Music/Someone/Test Disc";
        char second[64];
        snprintf(second, sizeof(second), "%s (2)", folder);
        setUp();
        if (forced) {
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
            names_during_cut("New Disc", "One");
        }
        stop_in_the_first_song(forced);
        other_disc(true);
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_EQUAL(4, files_in(folder));
        uint32_t before = crc_of_file(forced ? "/Music/Someone/New Disc/01 One.flac" : "/Music/Someone/Test Disc/01 One.flac");
        other_disc(false);
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_disc(second);
        TEST_ASSERT_EQUAL(4, files_in(second));
        TEST_ASSERT_EQUAL(4, files_in(folder));
        TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
        TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(forced ? "/Music/Someone/New Disc/01 One.flac" : "/Music/Someone/Test Disc/01 One.flac"));
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }
}

/* Nothing was saved under the old names, so nothing holds on to them. */
static void test_better_names_after_stopping_in_the_first_song(void) {
    enum { WRONG, NONE, FORCED };
    for (unsigned first = WRONG; first <= FORCED; first++) {
        setUp();
        if (first == FORCED) {
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        }
        names_during_cut("Bad Nmaes", "Uno");
        if (first == NONE) s_drive.cd_text = NULL;
        stop_in_the_first_song(first == FORCED);
        s_drive.cd_text = s_text;
        names_during_cut("Good Names", "One");
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        TEST_ASSERT_EQUAL_STRING("Good Names", s_last.album);
        check_disc("/Music/Someone/Good Names");
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Good Names"));
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone")); /* and no empty folder */
        TEST_ASSERT_EQUAL(1, files_in("/Music"));
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }
}

/* Exactly where the first song was going. */
static void test_a_strangers_file_in_place_of_the_first_song(void) {
    char contents[32];
    stop_in_the_first_song(false);
    run_shell("mkdir -p 'card_stopped/Music/Someone/Test Disc' && printf original > 'card_stopped/Music/Someone/Test Disc/01 One.flac'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    slurp("/Music/Someone/Test Disc/01 One.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc (2)");

    /* It can also turn up while the song is being copied again. */
    setUp();
    stop_in_the_first_song(false);
    s_put_in_the_way = "/Music/Someone/Test Disc/01 One.flac";
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_NULL(s_put_in_the_way);
    slurp("/Music/Someone/Test Disc/01 One.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
}

/* With songs there, the copy does not start over: that would split the album. */
static void test_a_strangers_file_after_some_songs(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    unsigned all = s_reports;
    setUp();
    s_stop_at = all / 2u;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(false));
    s_stop_at = 0;
    TEST_ASSERT_TRUE(s_host.files.exists(s_host.files.context, "/Music/Someone/Test Disc/01 One.flac"));
    run_shell("printf original > 'card_stopped/Music/Someone/Test Disc/04 Four.flac'");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(0, unlink("card_stopped/Music/Someone/Test Disc/04 Four.flac"));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/Test Disc");
}

/* A first copy whose first song was saved just before the card went away does go on
 * under its names, and only in its folder. */
static bool cut_after_the_first_song(void *context, const char *from, const char *to, bool replace) {
    if (!rename_until_cut(context, from, to, replace)) return false;
    if (strcmp(to, "/Music/Someone/Test Disc/01 One.flac") == 0) s_cut_before = s_steps + 1u;
    return true;
}

static const char FIRST_SONG[] = "/Music/Someone/Test Disc/01 One.flac";

static void restore_cut_card(void) {
    TEST_ASSERT_TRUE(s_card.broken);
    s_card.broken = false;
    s_host.files = PosixFiles(&s_card);
}

static void cut_before_logging_first_song(void) {
    s_steps = s_cut_before = 0;
    s_host.files.rename = cut_after_the_first_song;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    restore_cut_card();
    check_track(FIRST_SONG, 0);
}

static void test_a_first_copy_cut_after_its_first_song(void) {
    char contents[32];
    cut_before_logging_first_song();
    names_during_cut("Other Disc", "Uno");

    run_shell("printf original > 'card_stopped/Music/Someone/Test Disc/02 Two.flac'");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    slurp("/Music/Someone/Test Disc/02 Two.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));

    TEST_ASSERT_EQUAL(0, unlink("card_stopped/Music/Someone/Test Disc/02 Two.flac"));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/Test Disc");
}

/* A single failed read of the FLAC cannot tell us that the song is absent.
 * The next insertion still needs the same log and the same file. */
static const char *s_unreadable_path;
static DockFile *s_trouble_reading;
static bool s_read_failed;

static DockFile *watch_read(void *context, const char *path, bool write) {
    DockFile *file = PosixFiles(&s_card).open(context, path, write);
    if (!write && !s_read_failed && strcmp(path, s_unreadable_path) == 0) s_trouble_reading = file;
    return file;
}

static bool fail_one_read(DockFile *file, void *data, size_t size, size_t *got) {
    if (file == s_trouble_reading) {
        s_trouble_reading = NULL;
        s_read_failed = true;
        *got = 0u;
        return false;
    }
    return PosixFiles(&s_card).read(file, data, size, got);
}

static void check_retry_after_read_error(const char *path) {
    char saved[8192], after[8192];
    read_log_of_disc(saved);
    uint32_t before = crc_of_file(FIRST_SONG);
    s_unreadable_path = path;
    s_trouble_reading = NULL;
    s_read_failed = false;
    s_host.files.open = watch_read;
    s_host.files.read = fail_one_read;
    RipResult result = rip(false);
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_TRUE(s_read_failed);
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, result);
    read_log_of_disc(after);
    TEST_ASSERT_EQUAL_STRING(saved, after);
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc");
}

static bool stop_at_song_two(void *context, const RipStatus *status) {
    return report(context, status) && !(status->track == 2 && status->stage == RIP_STAGE_COPYING);
}

static void test_read_error_checking_a_logged_song(void) {
    char log[8192];
    s_host.report = stop_at_song_two;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(false));
    s_host.report = report;
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL(strstr(log, "\ntrack 1 "));
    TEST_ASSERT_NOT_NULL(strstr(log, "\npending 2 "));
    check_retry_after_read_error(FIRST_SONG);
}

static void test_read_error_checking_a_pending_song(void) {
    cut_before_logging_first_song();
    check_retry_after_read_error(FIRST_SONG);
}

static void test_read_error_checking_the_log(void) {
    cut_before_logging_first_song();
    char path[64];
    snprintf(path, sizeof(path), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    check_retry_after_read_error(path);
}

static void test_a_forced_copy_can_still_use_its_saved_names(void) {
    s_drive.cd_text = NULL;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text = s_text;
    names_during_cut("New Disc", "One");
    stop_in_the_first_song(true);
    s_drive.cd_text = NULL;
    finish_after_first_install();
    TEST_ASSERT_EQUAL_STRING("New Disc", s_last.album);
    TEST_ASSERT_EQUAL(1, files_in("/Music"));
}

static void check_better_names_on_retry(void) {
    TEST_ASSERT_EQUAL_STRING("Better", s_last.album);
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Better"));
    check_track("/Music/Someone/Better/01 Uno.flac", 0);
    check_track("/Music/Someone/Better/02 Two.flac", 1);
    check_track("/Music/Someone/Better/03 Three.flac", 2);
    check_track("/Music/Someone/Better/04 Four.flac", 3);
}

static void test_a_cut_before_restoring_an_album_of_kept_songs(void) {
    char log[8192];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    uint32_t original = crc_of_file(FIRST_SONG);
    for (unsigned i = 0; i < 4; i++) ruin(i, i);
    s_steps = 0;
    s_cut_before = 6; /* after the initial log and four kept songs, before the final log */
    s_host.files.rename = rename_until_cut;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    restore_cut_card();
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL(strstr(log, "\nreplacing\n"));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nkept 4\n"));
    TEST_ASSERT_NULL(strstr(log, "\npending "));
    s_drive.scratches = 0;
    names_during_cut("Better", "Uno");
    TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(false));
    TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
    TEST_ASSERT_EQUAL_HEX32(original, crc_of_file(FIRST_SONG));
    check_disc("/Music/Someone/Test Disc");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    check_better_names_on_retry();
}

static void test_the_original_file_can_be_at_the_pending_path(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    uint32_t original = crc_of_file(FIRST_SONG);
    stop_in_the_first_song(true);
    TEST_ASSERT_EQUAL_HEX32(original, crc_of_file(FIRST_SONG));
    names_during_cut("Better", "Uno");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_better_names_on_retry();
}

/* The log and file names are identical on either side of the rename.
 * Only a completed install gets the new measurements and fixes the names. */
static void test_interrupting_an_in_place_install(void) {
    for (unsigned cut = 2; cut <= 3; cut++) {
        setUp();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        s_drive.scratches = 1;
        s_drive.scratch[0] = (Scratch){ .first = 1000, .count = 5, .unreadable = true };
        s_steps = 0;
        s_cut_before = cut;
        s_host.files.rename = rename_until_cut;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
        restore_cut_card();
        s_drive.scratches = 0;
        names_during_cut("Better", "Uno");
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        if (cut == 2) {
            check_better_names_on_retry();
            TEST_ASSERT_EQUAL(0, s_last.doubtful);
        } else {
            TEST_ASSERT_EQUAL_STRING("Test Disc", s_last.album);
            TEST_ASSERT_EQUAL(6, s_last.doubtful);
            char log[8192];
            read_log_of_disc(log);
            TEST_ASSERT_NOT_NULL(strstr(log, "\nspot 1 999 6\n"));
            TEST_ASSERT_NULL(strstr(log, "\ninstall "));
        }
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }
}

static void test_a_different_copy_in_place_of_a_pending_song(void) {
    cut_before_logging_first_song();
    run_shell("cd 'card_stopped/Music/Someone/Test Disc' && mv '01 One.flac' saved && cp saved '01 One.flac'");
    edit_file(FIRST_SONG, "TITLE=One", "TITLE=Own");
    uint32_t before = crc_of_file(FIRST_SONG);
    names_during_cut("Better", "Uno");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    run_shell("cd 'card_stopped/Music/Someone/Test Disc' && mv saved '01 One.flac'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
}

/* The old first song is still there. Only the second song of the proposed
 * replacement collides with the album copied while the first was stopped. */
static void test_a_collision_after_stopping_an_in_place_copy(void) {
    static const char *const next[] = { "One", "Dos", "Three", "Four" };
    static const char *const second[] = { "Uno", "Dos", "Tres", "Cuatro" };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", next, NULL, 4);
    stop_in_the_first_song(true);
    other_disc(true);
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", second, NULL, 4);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(8, files_in("/Music/Someone/Test Disc"));
    char path[128];
    uint32_t before[4];
    for (unsigned i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "/Music/Someone/Test Disc/%02u %s.flac", i + 1, second[i]);
        before[i] = crc_of_file(path);
    }
    other_disc(false);
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", next, NULL, 4);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc (2)"));
    for (unsigned i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "/Music/Someone/Test Disc/%02u %s.flac", i + 1, second[i]);
        TEST_ASSERT_EQUAL_HEX32(before[i], crc_of_file(path));
        snprintf(path, sizeof(path), "/Music/Someone/Test Disc (2)/%02u %s.flac", i + 1, next[i]);
        check_track(path, i);
    }
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

static void test_a_pending_song_the_drive_can_no_longer_read(void) {
    cut_before_logging_first_song();
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL_HEX32(Crc32(0, s_pcm, 2500u * 2352u), s_ripper.track[0].crc);
    TEST_ASSERT_GREATER_THAN(0, s_ripper.track[0].blocks);
    check_disc("/Music/Someone/Test Disc");
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc");
}

/* Earlier docks recorded the pending destination but no measurements
 * for the install. A failed reread must still leave one tracked copy. */
static void test_a_pending_song_from_an_older_log(void) {
    for (unsigned forced = 0; forced <= 1; forced++) {
        setUp();
        if (forced) {
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
            names_during_cut("Test Disc", "Uno");
        }
        s_steps = 0;
        s_cut_before = 3;
        s_host.files.rename = rename_until_cut;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(forced));
        restore_cut_card();
        run_shell("sed -i.old -E '/^(ready|install) /d' card_stopped/.nuno/rips/*.txt");
        ruin(0, 0);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL_STRING("Song 1 can't be read. Old copy kept.", s_last.message);
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
        check_disc("/Music/Someone/Test Disc");
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }
}

/* --- The same album, copied over from another player while a copy is stopped --- */

static unsigned s_stop_in;
static bool stop_in_a_song(void *context, const RipStatus *status) {
    return report(context, status) && !(status->track == s_stop_in && status->stage == RIP_STAGE_COPYING);
}

/* What the other player has. Its owner changed a name in every song, so that nobody can take them for ours. */
static void make_the_other_players_album(const char *album) {
    static const char *const names[][2] = { { "01 One", "TITLE=One" }, { "02 Two", "TITLE=Two" }, { "03 Three", "TITLE=Three" }, { "04 Four", "TITLE=Four" } };
    char path[128], other[16], command[256];
    setUp();
    names_during_cut(album, "One");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    for (unsigned i = 0; i < 4; i++) {
        snprintf(path, sizeof(path), "/Music/Someone/%s/%s.flac", album, names[i][0]);
        strcpy(other, names[i][1]);
        other[6] = 'X';
        edit_file(path, names[i][1], other);
    }
    snprintf(command, sizeof(command), "rm -rf their_album && mv 'card_copied/Music/Someone/%s' their_album", album);
    run_shell(command);
    setUp();
}

/* Each is a new file, also if there was one of that name. */
static void copy_theirs_over(const char *album, const char *songs) {
    char command[400];
    snprintf(command, sizeof(command), "to='card_copied/Music/Someone/%s' && mkdir -p \"$to\" && for song in their_album/%s; do "
             "cp \"$song\" \"$to/new\" && mv -f \"$to/new\" \"$to/${song#*/}\" || exit 1; done", album, songs);
    run_shell(command);
}

static void check_theirs(const char *album) {
    char command[256];
    snprintf(command, sizeof(command), "diff -r their_album 'card_copied/Music/Someone/%s'", album);
    run_shell(command);
}

static void stop_in_song(unsigned song, bool forced) {
    s_stop_in = song;
    s_host.report = stop_in_a_song;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(forced));
    s_host.report = report;
}

/* A forced one goes to a new folder. */
static void start_copy(bool forced) {
    setUp();
    if (forced) {
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        names_during_cut("New Disc", "One");
    }
}

/* With one less, the last tag becomes spare bytes that belong to none, as another program could leave them. */
static void change_number_of_tags(const char *path, int by) {
    uint8_t head[1024];
    char full[2048];
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    FILE *file = fopen(full, "r+b");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, full);
    TEST_ASSERT_EQUAL_size_t(sizeof(head), fread(head, 1, sizeof(head), file));
    TEST_ASSERT_EQUAL(4, head[42] & 0x7F); /* the tags come right after the stream information */
    unsigned number = 46u + 4u + head[46];
    TEST_ASSERT_EQUAL(12, head[number] + (by > 0));
    fseek(file, (long)number, SEEK_SET);
    fputc(head[number] + by, file);
    fclose(file);
}

/* Some programs add a second block of tags, though there may only be one. */
static void double_the_tags(const char *path) {
    static uint8_t data[8u << 20];
    char full[2048];
    snprintf(full, sizeof(full), "%s%s", s_card.root, path);
    FILE *file = fopen(full, "rb");
    TEST_ASSERT_NOT_NULL_MESSAGE(file, full);
    size_t size = fread(data, 1, sizeof(data), file);
    fclose(file);
    TEST_ASSERT_EQUAL(4, data[42]);
    size_t block = 4u + ((size_t)data[43] << 16 | (size_t)data[44] << 8 | data[45]);
    file = fopen(full, "wb");
    fwrite(data, 1, 42u + block, file);
    fwrite(data + 42u, 1, size - 42u, file);
    TEST_ASSERT_EQUAL(0, fclose(file));
}

static void check_log_is_complete(void) {
    char log[8192];
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(log, "\ncomplete\n"), log);
}

/* Then the folder has the whole album without us, so there is nothing to do. Somebody who insisted on
 * a new copy, or does now, gets one in a folder of its own. Theirs is left alone either way. */
static void check_beside_theirs(const char *album, bool insisted, const char *where) {
    char ours[64];
    snprintf(ours, sizeof(ours), "/Music/Someone/%s (2)", album);
    if (!insisted) {
        uint32_t read = s_drive.sectors_read;
        TEST_ASSERT_EQUAL_MESSAGE(RIP_ALREADY_THERE, rip(false), where);
        TEST_ASSERT_EQUAL_STRING(album, s_last.album);
        TEST_ASSERT_EQUAL_MESSAGE(read, s_drive.sectors_read, where);
        TEST_ASSERT_EQUAL_MESSAGE(1, files_in("/Music/Someone"), where);
        TEST_ASSERT_FALSE_MESSAGE(s_host.files.exists(&s_card, LOG_FOLDER "/copying.tmp"), where);
        check_theirs(album);
    }
    TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, rip(!insisted), where);
    check_theirs(album);
    check_disc(ours);
    TEST_ASSERT_EQUAL_MESSAGE(4, files_in(ours), where);
    TEST_ASSERT_EQUAL_MESSAGE(2, files_in("/Music/Someone"), where); /* the album from before has gone */
    TEST_ASSERT_EQUAL_MESSAGE(RIP_ALREADY_THERE, rip(false), where);
}

/* A failed lookup of the pending path must not give us permission to
 * replace whatever we find there on the next insertion. */
static const char *s_lookup_path;
static unsigned s_lookups;
static FileStatus fail_checkpoint_lookup(void *context, const char *path, uint64_t *id) {
    if (strcmp(path, s_lookup_path) == 0 && ++s_lookups == 2u) {
        return FILE_UNKNOWN; /* the first call was the folder check */
    }
    return PosixFiles(&s_card).identify(context, path, id);
}

static void test_failed_lookup_then_pending_song_supplied(void) {
    make_the_other_players_album("Test Disc");
    s_lookup_path = FIRST_SONG;
    s_lookups = 0;
    s_host.files.identify = fail_checkpoint_lookup;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_FALSE(s_host.files.exists(&s_card, LOG_FOLDER "/new.tmp"));
    s_host.files = PosixFiles(&s_card);
    copy_theirs_over("Test Disc", "01*");
    uint32_t before = crc_of_file(FIRST_SONG);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
    check_disc("/Music/Someone/Test Disc (2)");

    setUp();
    s_lookup_path = "/Music/Someone/Test Disc/04 Four.flac";
    s_lookups = 0;
    s_host.files.identify = fail_checkpoint_lookup;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    s_host.files = PosixFiles(&s_card);
    copy_theirs_over("Test Disc", "04*");
    before = crc_of_file(s_lookup_path);
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(s_lookup_path));
}

static void test_an_unrelated_file_reuses_the_pending_file_id(void) {
    cut_before_logging_first_song();
    run_shell("printf data > 'card_copied/Music/Someone/Test Disc/01 One.flac'");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    char contents[32];
    slurp(FIRST_SONG, contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("data", contents);
    check_disc("/Music/Someone/Test Disc (2)");
}

static void cut_removing_original(void *context, const char *path) {
    if (strcmp(path, "/Music/Someone/Test Disc/02 Two.flac") == 0) s_card.broken = true;
    else PosixFiles(&s_card).remove(context, path);
}

static void test_manual_song_after_move_rollback(void) {
    make_the_other_players_album("New Disc");
    const char *song = "/Music/Someone/New Disc/02 Two.flac";
    for (unsigned cut = 0; cut < 2; cut++) {
        start_copy(true);
        ruin(0, 1);
        s_host.files.remove = cut ? cut_removing_original : protect_song_two;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
        if (cut) restore_cut_card();
        else s_host.files = PosixFiles(&s_card);
        TEST_ASSERT_EQUAL(cut, s_host.files.exists(&s_card, song));
        copy_theirs_over("New Disc", "02*");
        uint32_t before = crc_of_file(song);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(song));
        check_disc("/Music/Someone/New Disc (2)");
    }
}

static void test_supplied_song_after_final_log_cut(void) {
    make_the_other_players_album("Test Disc");
    ruin(0, 3);
    s_steps = 0;
    s_cut_before = 9; /* initial log, three installs and logs, missing song, then complete */
    s_host.files.rename = rename_until_cut;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    restore_cut_card();
    s_drive.scratches = 0;
    copy_theirs_over("Test Disc", "04*");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    check_disc("/Music/Someone/Test Disc (2)");
}

/* Another program has been at a song of ours. That is no reason to stop, let alone to blame the card. */
static void album_tags_of(const char *path, char out[64]) {
    Heard heard = listen(path);
    const char *gain = strstr(heard.tags, "REPLAYGAIN_ALBUM_GAIN="), *peak = strstr(heard.tags, "REPLAYGAIN_ALBUM_PEAK=");
    TEST_ASSERT_TRUE(gain && peak);
    snprintf(out, 64, "%.9s %.8s", gain + 22, peak + 22);
    free(heard.pcm);
}

static unsigned s_edits;
static DockFile *cut_before_an_edit(void *context, const char *path) {
    if (strstr(path, ".flac") && s_ripper.status.stage == RIP_STAGE_FINISHING && s_edits-- == 0u) {
        s_card.broken = true;
        return NULL;
    }
    return PosixFiles(&s_card).edit(context, path);
}

static void test_tags_that_another_program_left(void) {
    setUp();
    stop_in_song(3, false);
    change_number_of_tags(FIRST_SONG, -1);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_log_is_complete();
    change_number_of_tags(FIRST_SONG, 1); /* the decoder doesn't like them either */
    check_disc("/Music/Someone/Test Disc");

    /* The same for a song that has to move, as the disc can't be read there any more. */
    change_number_of_tags(FIRST_SONG, -1);
    names_during_cut("New Disc", "One");
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    check_disc("/Music/Someone/New Disc");
    check_log_is_complete();
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));

    double_the_tags("/Music/Someone/New Disc/01 One.flac");
    names_during_cut("Test Disc", "One");
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    check_disc("/Music/Someone/Test Disc");
    check_log_is_complete();
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));

    /* The copy went on with it, so it is still ours after a cut in the last step. */
    setUp();
    stop_in_song(3, false);
    change_number_of_tags(FIRST_SONG, -1);
    s_edits = 3;
    s_host.files.edit = cut_before_an_edit;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    restore_cut_card();
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_log_is_complete();

    /* But a whole album that has changed since the cut is left alone. */
    setUp();
    s_edits = 3;
    s_host.files.edit = cut_before_an_edit;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    restore_cut_card();
    change_number_of_tags(FIRST_SONG, -1);
    char before[64], after[64];
    album_tags_of("/Music/Someone/Test Disc/04 Four.flac", before);
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    album_tags_of("/Music/Someone/Test Disc/04 Four.flac", after);
    TEST_ASSERT_EQUAL_STRING(before, after);
}

static FileStatus fail_first_song_id(void *context, const char *path, uint64_t *id) {
    if (id && !strcmp(path, FIRST_SONG)) return FILE_UNKNOWN;
    return PosixFiles(&s_card).identify(context, path, id);
}

/* A song with strange tags still has a file ID. Keep it across checkpoints until the tags
 * make sense again, then notice even an in-place change. */
static void test_replacing_a_song_with_strange_tags(void) {
    make_the_other_players_album("Test Disc");
    enum { REPLACED, REPAIRED, REPAIRED_OLDER_LOG };
    for (unsigned kind = REPLACED; kind <= REPAIRED_OLDER_LOG; kind++) {
        setUp();
        stop_in_song(3, false);
        change_number_of_tags(FIRST_SONG, -1);
        stop_in_song(4, false);
        if (kind == REPAIRED_OLDER_LOG) run_shell("sed -i.old '/^identity /d' card_copied/.nuno/rips/*.txt");
        if (kind != REPLACED) change_number_of_tags(FIRST_SONG, 1);
        s_edits = 0;
        s_host.files.edit = cut_before_an_edit;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
        restore_cut_card();

        if (kind == REPLACED) {
            copy_theirs_over("Test Disc", "01*");
            s_host.files.identify = fail_first_song_id;
            TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
            s_host.files = PosixFiles(&s_card);
        }
        TEST_ASSERT_EQUAL(TAG_CHANGED, FlacWriter_PatchTag(&s_host.files, FIRST_SONG, "REPLAYGAIN_ALBUM_GAIN", "+09.99 dB"));
        uint32_t before = crc_of_file(FIRST_SONG);
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
        TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
    }
}

/* A forced copy can keep a song from a complete log, which has no identity records. */
static void test_replacing_a_kept_song_with_strange_tags(void) {
    make_the_other_players_album("Test Disc");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    change_number_of_tags(FIRST_SONG, -1);
    ruin(0, 0);
    s_edits = 0;
    s_host.files.edit = cut_before_an_edit;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    restore_cut_card();
    copy_theirs_over("Test Disc", "01*");
    uint32_t before = crc_of_file(FIRST_SONG);
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
    check_disc("/Music/Someone/Test Disc (2)");
}

/* The last two tags, including the disc ID, are there despite what the count says. */
static void test_moving_a_song_with_uncounted_tags(void) {
    start_copy(true);
    change_number_of_tags(FIRST_SONG, -2);
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    check_log_is_complete();
    check_disc("/Music/Someone/New Disc");
    Heard heard = listen("/Music/Someone/New Disc/01 One.flac");
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "MUSICBRAINZ_DISCID="));
    TEST_ASSERT_NOT_NULL(strstr(heard.tags, "ENCODEDBY=Nuno Disc Ripper\n"));
    free(heard.pcm);

    /* A program can also have erased that last tag and left the space behind. */
    start_copy(true);
    change_number_of_tags(FIRST_SONG, -1);
    char path[2048];
    snprintf(path, sizeof(path), "%s%s", s_card.root, FIRST_SONG);
    FILE *file = fopen(path, "r+b");
    TEST_ASSERT_NOT_NULL(file);
    uint8_t head[46], spare[4u + sizeof("ENCODEDBY=Nuno Disc Ripper") - 1u] = {0};
    TEST_ASSERT_EQUAL(sizeof(head), fread(head, 1, sizeof(head), file));
    long length = (long)head[43] << 16 | (long)head[44] << 8 | head[45];
    TEST_ASSERT_EQUAL(0, fseek(file, length - (long)sizeof(spare), SEEK_CUR));
    TEST_ASSERT_EQUAL(sizeof(spare), fwrite(spare, 1, sizeof(spare), file));
    TEST_ASSERT_EQUAL(0, fclose(file));
    ruin(0, 0);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(true));
    check_disc("/Music/Someone/New Disc");
    check_log_is_complete();
}

/* A bad block length can make the audio look like spare bytes after the last tag.
 * Preserve the original until that length is repaired. */
static void test_moving_a_song_with_an_overlong_comment_block(void) {
    char path[2048];
    for (unsigned to_end = 0; to_end < 2; to_end++) {
        start_copy(true);
        ruin(0, 0);
        snprintf(path, sizeof(path), "%s%s", s_card.root, FIRST_SONG);
        FILE *file = fopen(path, "r+b");
        TEST_ASSERT_NOT_NULL(file);
        uint8_t head[4];
        TEST_ASSERT_EQUAL(0, fseek(file, 42, SEEK_SET));
        TEST_ASSERT_EQUAL(4, fread(head, 1, 4, file));
        TEST_ASSERT_EQUAL(4, head[0]);
        if (to_end) {
            TEST_ASSERT_EQUAL(0, fseek(file, 0, SEEK_END));
            long bytes = ftell(file) - 46;
            TEST_ASSERT_EQUAL(0, fseek(file, 42, SEEK_SET));
            fputc(0x84, file); /* last block, to the end of the file */
            fputc(bytes >> 16, file), fputc(bytes >> 8, file), fputc(bytes, file);
        } else {
            TEST_ASSERT_EQUAL(0, fseek(file, 43, SEEK_SET));
            fputc(0x10, file); /* one bad byte extends the block into the audio */
        }
        TEST_ASSERT_EQUAL(0, fclose(file));
        uint32_t before = crc_of_file(FIRST_SONG);
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
        TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
        TEST_ASSERT_FALSE(s_host.files.exists(&s_card, "/Music/Someone/New Disc/01 One.flac"));

        file = fopen(path, "r+b");
        TEST_ASSERT_NOT_NULL(file);
        TEST_ASSERT_EQUAL(0, fseek(file, 42, SEEK_SET));
        TEST_ASSERT_EQUAL(4, fwrite(head, 1, 4, file));
        TEST_ASSERT_EQUAL(0, fclose(file));
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        check_log_is_complete();
        check_disc("/Music/Someone/New Disc");
    }
}

/* Only the first matching field is patched. A second gain or peak has to
 * stay part of the fixed checksum, including while we finish the first. */
static void test_duplicate_album_fields(void) {
    for (unsigned edits = 1; edits <= 2; edits++) {
        setUp();
        stop_in_song(3, false);
        edit_file(FIRST_SONG, "REPLAYGAIN_TRACK_GAIN=", "replaygain_album_gain=");
        edit_file(FIRST_SONG, "REPLAYGAIN_TRACK_PEAK=", "replaygain_album_peak=");
        s_edits = edits;
        s_host.files.edit = cut_before_an_edit;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
        restore_cut_card();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_log_is_complete();
        char one[64], two[64];
        album_tags_of(FIRST_SONG, one);
        album_tags_of("/Music/Someone/Test Disc/02 Two.flac", two);
        TEST_ASSERT_EQUAL_STRING(two, one);
    }
}

static unsigned value_offset(const char *path, const char *key) {
    char head[1024];
    slurp(path, head, sizeof(head));
    size_t n = strlen(key);
    for (unsigned i = 0; i + n < sizeof(head); i++) {
        if (!memcmp(head + i, key, n)) return i + n;
    }
    TEST_FAIL_MESSAGE(key);
    return 0;
}

/* Put the value three bytes before the end of the first sector without
 * changing the comments or the audio. The move must account for this block. */
static void pad_before_comments(const char *key) {
    char path[2048];
    snprintf(path, sizeof(path), "%s%s", s_card.root, FIRST_SONG);
    FLAC__Metadata_SimpleIterator *it = FLAC__metadata_simple_iterator_new();
    FLAC__StreamMetadata *pad = FLAC__metadata_object_new(FLAC__METADATA_TYPE_PADDING);
    TEST_ASSERT_NOT_NULL(it);
    TEST_ASSERT_NOT_NULL(pad);
    TEST_ASSERT_TRUE(FLAC__metadata_simple_iterator_init(it, path, false, false));
    pad->length = 509u - value_offset(FIRST_SONG, key) - 4u;
    TEST_ASSERT_TRUE(FLAC__metadata_simple_iterator_insert_block_after(it, pad, false));
    FLAC__metadata_object_delete(pad);
    FLAC__metadata_simple_iterator_delete(it);
    TEST_ASSERT_EQUAL(509, value_offset(FIRST_SONG, key));
}

static void test_album_fields_of_a_moved_song_fit_a_sector(void) {
    const char *moved = "/Music/Someone/New Disc/01 One.flac";
    for (unsigned peak = 0; peak <= 1; peak++) {
        const char *key = peak ? "REPLAYGAIN_ALBUM_PEAK=" : "REPLAYGAIN_ALBUM_GAIN=";
        start_copy(true);
        pad_before_comments(key);
        ruin(0, 0);
        s_edits = peak ? 2 : 1;
        s_host.files.edit = cut_before_an_edit;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
        restore_cut_card();
        unsigned at = value_offset(moved, key);
        TEST_ASSERT_EQUAL(at / 512u, (at + (peak ? 7u : 8u)) / 512u);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        check_log_is_complete();
        check_disc("/Music/Someone/New Disc");
    }
}

/* A tag edited in place can already cross the boundary. Let only the
 * first sector reach the card. A change to the other sector is external. */
static size_t s_split_width;
static bool write_first_sector(DockFile *file, const void *data, size_t size) {
    if (s_ripper.status.stage == RIP_STAGE_FINISHING && size == s_split_width) {
        TEST_ASSERT_TRUE(PosixFiles(&s_card).write(file, data, 3u));
        s_card.broken = true;
        return false;
    }
    return PosixFiles(&s_card).write(file, data, size);
}

static void test_a_cut_inside_an_album_field_in_place(void) {
    for (unsigned kind = 0; kind < 4; kind++) {
        bool peak = kind & 1u, changed = kind & 2u;
        setUp();
        stop_in_song(3, false);
        pad_before_comments(peak ? "REPLAYGAIN_ALBUM_PEAK=" : "REPLAYGAIN_ALBUM_GAIN=");
        s_split_width = peak ? 8u : 9u;
        s_host.files.write = write_first_sector;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
        restore_cut_card();
        if (changed) {
            DockFile *file = s_host.files.edit(&s_card, FIRST_SONG);
            TEST_ASSERT_NOT_NULL(file);
            TEST_ASSERT_TRUE(s_host.files.seek(file, 513u));
            TEST_ASSERT_TRUE(s_host.files.write(file, "9", 1u));
            TEST_ASSERT_TRUE(s_host.files.close(file));
            uint32_t before = crc_of_file(FIRST_SONG);
            TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
            TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
        } else {
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
            check_log_is_complete();
            char one[64], two[64];
            album_tags_of(FIRST_SONG, one);
            album_tags_of("/Music/Someone/Test Disc/02 Two.flac", two);
            TEST_ASSERT_EQUAL_STRING(two, one);
        }
    }
}

static bool cut_after_song_three(void *context, const char *from, const char *to, bool replace) {
    bool ok = PosixFiles(&s_card).rename(context, from, to, replace);
    s_card.broken = s_card.broken || strstr(to, "/03 ") != NULL;
    return ok;
}

/* Song three can't be read at first, and the copy is cut while it writes the album's gain, which goes by the
 * other three. With the disc clean again, all four count. All this time the album is ours. */
static void test_our_own_album_after_a_cut_while_tagging(void) {
    static const char *const songs[] = { "/01 One.flac", "/02 Two.flac", "/03 Three.flac", "/04 Four.flac" };
    int16_t *pcm = (int16_t *)(void *)(s_pcm + START[2] * 2352u);
    size_t samples = (START[3] - START[2]) * 1176u;
    char before[64], after[64], path[128];
    int16_t *quiet = malloc(samples * 2u);
    memcpy(quiet, pcm, samples * 2u);
    for (size_t i = 0; i < samples; i++) pcm[i] = (int16_t)(pcm[i] < -16383 ? -32767 : pcm[i] > 16383 ? 32767 : 2 * pcm[i]);
    for (unsigned edits = 0; edits <= 6; edits++) { /* two for each song */
        for (unsigned twice = 0; twice < 2; twice++) {
            setUp();
            ruin(0, 2);
            s_edits = edits;
            s_host.files.edit = cut_before_an_edit;
            TEST_ASSERT_EQUAL(edits < 6 ? RIP_CARD_FAILED : RIP_PARTLY, rip(false));
            if (edits < 6) restore_cut_card();
            else s_host.files = PosixFiles(&s_card);
            album_tags_of(FIRST_SONG, before);
            s_drive.scratches = 0;
            if (twice) {
                s_host.files.rename = cut_after_song_three;
                TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
                restore_cut_card();
            }
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
            check_log_is_complete();
            check_disc("/Music/Someone/Test Disc");
            album_tags_of(FIRST_SONG, after);
            if (edits >= 2) TEST_ASSERT_TRUE_MESSAGE(strcmp(before, after) != 0 && strcmp(before + 10, after + 10) != 0, after);
            for (unsigned i = 1; i < 4; i++) {
                snprintf(path, sizeof(path), "/Music/Someone/Test Disc%s", songs[i]);
                album_tags_of(path, before);
                TEST_ASSERT_EQUAL_STRING(after, before);
            }
        }
    }
    memcpy(pcm, quiet, samples * 2u);
    free(quiet);
}

static void cut_before_first_name(void) {
    s_steps = 0;
    s_cut_before = 2; /* the log, and then the song */
    s_host.files.rename = rename_until_cut;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    restore_cut_card();
    TEST_ASSERT_TRUE(s_host.files.exists(&s_card, LOG_FOLDER "/copying.tmp"));
    TEST_ASSERT_FALSE(s_host.files.exists(&s_card, FIRST_SONG));
}

/* The copy is cut right before song one gets its name, so what is there later can't be ours. The log
 * has to say so, because the next disc takes the temporary file away. */
static void test_the_first_song_never_got_its_name(void) {
    make_the_other_players_album("Test Disc");
    for (unsigned kind = 0; kind < 4; kind++) {
        bool forced = kind & 1u, other = kind & 2u;
        setUp();
        cut_before_first_name();
        if (other) {
            other_disc(true);
            names_during_cut("Other", "This");
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
            other_disc(false);
            names_during_cut("Test Disc", "One");
        }
        copy_theirs_over("Test Disc", "01*");
        TEST_ASSERT_EQUAL(RIP_DONE, rip(forced));
        run_shell("cmp their_album/01* card_copied/Music/Someone/'Test Disc'/01*");
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
        check_disc("/Music/Someone/Test Disc (2)");
        TEST_ASSERT_EQUAL(other ? 3 : 2, files_in("/Music/Someone"));
        check_log_is_complete();
    }
}

static char s_read_only_log[PATH_ROOM];
static DockFile *edit_except_old_log(void *context, const char *path) {
    return strcmp(path, s_read_only_log) == 0 ? NULL : PosixFiles(&s_card).edit(context, path);
}

static void test_a_read_only_log_from_another_disc(void) {
    make_the_other_players_album("Test Disc");
    cut_before_first_name();
    snprintf(s_read_only_log, sizeof(s_read_only_log), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    uint32_t before = crc_of_file(s_read_only_log);
    copy_theirs_over("Test Disc", "01*");
    other_disc(true);
    names_during_cut("Other", "This");
    s_host.files.edit = edit_except_old_log;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_TRUE(s_host.files.exists(&s_card, LOG_FOLDER "/copying.tmp"));
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_FALSE(s_host.files.exists(&s_card, LOG_FOLDER "/copying.tmp"));
    TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(s_read_only_log));
    run_shell("cmp their_album/01* card_copied/Music/Someone/'Test Disc'/01*");
    check_log_is_complete();
}

/* The card fills up with only part of the cancellation written. */
static bool write_six_bytes(DockFile *file, const void *bytes, size_t size) {
    if (size > 6u) PosixFiles(&s_card).write(file, bytes, 6u);
    return false;
}

static void test_a_short_write_cancelling_an_install(void) {
    make_the_other_players_album("Test Disc");
    cut_before_first_name();
    other_disc(true);
    names_during_cut("Other", "This");
    s_host.files.write = write_six_bytes;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    TEST_ASSERT_TRUE(s_host.files.exists(&s_card, LOG_FOLDER "/copying.tmp"));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    other_disc(false);
    names_during_cut("Test Disc", "One");
    copy_theirs_over("Test Disc", "01*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    run_shell("cmp their_album/01* card_copied/Music/Someone/'Test Disc'/01*");
    check_disc("/Music/Someone/Test Disc (2)");
    check_log_is_complete();
}

static void test_force_before_first_checkpointed_song(void) {
    make_the_other_players_album("Test Disc");
    copy_theirs_over("Test Disc", "*");
    stop_in_song(1, true);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("Test Disc");
    check_disc("/Music/Someone/Test Disc (2)");
}

static void test_force_after_last_previous_song(void) {
    make_the_other_players_album("New Disc");
    ruin(0, 3);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    s_drive.scratches = 0;
    names_during_cut("New Disc", "One");
    stop_in_song(4, true);
    copy_theirs_over("New Disc", "*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("New Disc");
    check_disc("/Music/Someone/New Disc (2)");
}

static void test_the_album_is_copied_over_a_stopped_copy(void) {
    for (unsigned forced = 0; forced < 2; forced++) {
        const char *album = forced ? "New Disc" : "Test Disc";
        make_the_other_players_album(album);
        for (unsigned song = 1; song <= 4; song++) {
            char where[64];
            snprintf(where, sizeof(where), "forced %u, stopped in song %u", forced, song);
            start_copy(forced);
            stop_in_song(song, forced);
            copy_theirs_over(album, "*");
            check_beside_theirs(album, forced, where);
        }
    }
}

/* The same, but the card goes away just before or just after a song gets its name. */
static void test_the_album_is_copied_over_a_copy_that_was_cut(void) {
    for (unsigned forced = 0; forced < 2; forced++) {
        const char *album = forced ? "New Disc" : "Test Disc";
        make_the_other_players_album(album);
        for (unsigned cut = 2; cut <= 9; cut++) {
            char where[64];
            snprintf(where, sizeof(where), "forced %u, cut before rename %u", forced, cut);
            start_copy(forced);
            s_steps = 0;
            s_cut_before = cut;
            s_host.files.rename = rename_until_cut;
            TEST_ASSERT_EQUAL_MESSAGE(RIP_CARD_FAILED, rip(forced), where);
            restore_cut_card();
            copy_theirs_over(album, "*");
            check_beside_theirs(album, forced, where);
        }
    }
}

/* One song isn't the album. The next copy goes elsewhere if we have none there yet, and else it
 * stops until somebody has sorted it out. It never takes their song for one of ours. */
static void test_one_song_is_copied_over_a_stopped_copy(void) {
    make_the_other_players_album("Test Disc");
    stop_in_song(1, false);
    copy_theirs_over("Test Disc", "01*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    run_shell("cmp their_album/01* card_copied/Music/Someone/'Test Disc'/01*");
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc (2)");

    setUp();
    stop_in_song(2, false);
    copy_theirs_over("Test Disc", "02*");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    run_shell("cmp their_album/02* card_copied/Music/Someone/'Test Disc'/02*");
    run_shell("rm card_copied/Music/Someone/'Test Disc'/02*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/Test Disc");
}

/* Those don't say whether the next song was installed. With the rest there too, it can't matter. */
static void test_the_album_is_copied_over_with_an_older_log(void) {
    make_the_other_players_album("Test Disc");
    for (unsigned song = 1; song <= 3; song++) {
        setUp();
        stop_in_song(song, false);
        run_shell("sed -i.old -E '/^install /d' card_copied/.nuno/rips/*.txt");
        copy_theirs_over("Test Disc", "*");
        check_beside_theirs("Test Disc", false, "older log");
    }
}

/* They have the song that we couldn't read, or the whole album on a card we have never seen. */
/* The song that they added is in the way in the old folder, but the fresh copy doesn't go there. */
static void test_a_stopped_fresh_copy_of_an_album_that_somebody_completed(void) {
    make_the_other_players_album("Test Disc");
    for (unsigned insist = 0; insist < 2; insist++) {
        setUp();
        ruin(0, 2);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        copy_theirs_over("Test Disc", "03*");
        ruin(1, 0); /* so the old copy of this one is kept */
        stop_in_song(2, true);
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(insist));
        TEST_ASSERT_EQUAL(3, files_in("/Music/Someone/Test Disc (2)"));
        s_drive.scratches = 0;
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        check_disc("/Music/Someone/Test Disc (2)");
        check_log_is_complete();
        TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone/Test Disc"));
        run_shell("cmp their_album/03* card_copied/Music/Someone/'Test Disc'/03*");
    }
}
static void test_songs_that_somebody_added(void) {
    make_the_other_players_album("Test Disc");
    ruin(0, 1), ruin(1, 2);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    copy_theirs_over("Test Disc", "02*");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false)); /* in the way of a copy that isn't finished */
    copy_theirs_over("Test Disc", "03*");
    for (unsigned clean = 0; clean < 2; clean++) {
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
        run_shell("cmp their_album/02* card_copied/Music/Someone/'Test Disc'/02*");
        run_shell("cmp their_album/03* card_copied/Music/Someone/'Test Disc'/03*");
        s_drive.scratches = 0;
    }
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true)); /* that replaces ours, and only ours */
    run_shell("cmp their_album/02* card_copied/Music/Someone/'Test Disc'/02*");
    run_shell("cmp their_album/03* card_copied/Music/Someone/'Test Disc'/03*");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone/Test Disc"));
    check_disc("/Music/Someone/Test Disc (2)");

    setUp();
    copy_theirs_over("Test Disc", "*");
    check_beside_theirs("Test Disc", false, "no log");

    /* The disc may have other names by now, as the stopped copy did when they came. */
    setUp();
    stop_in_song(2, false);
    copy_theirs_over("Test Disc", "*");
    names_during_cut("New Disc", "One");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_theirs("Test Disc");

    /* A new copy was wanted, and still is if the old album has gone since. */
    make_the_other_players_album("New Disc");
    start_copy(true);
    stop_in_song(1, true);
    run_shell("rm -r 'card_copied/Music/Someone/Test Disc'");
    copy_theirs_over("New Disc", "*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("New Disc");
    check_disc("/Music/Someone/New Disc (2)");
    make_the_other_players_album("Test Disc");

    /* It is also there if a numbered folder has it. */
    setUp();
    copy_theirs_over("Test Disc (2)", "*");
    run_shell("mkdir 'card_copied/Music/Someone/Test Disc' && printf original > 'card_copied/Music/Someone/Test Disc/01 One.flac'");
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    check_theirs("Test Disc (2)");

    /* But not if a song is missing, or if it is another disc. */
    setUp();
    copy_theirs_over("Test Disc", "0[123]*");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc (2)");
    setUp();
    copy_theirs_over("Test Disc", "*");
    other_disc(true);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("Test Disc");
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc (2)"));
}

/* A forced copy gives the songs new names in the same folder. Those still under their old names are
 * ours, and go when they have been copied. Song two has the same name as before, so theirs is there now. */
static void test_the_album_is_copied_over_old_names(void) {
    static const char *const old[] = { "Uno", "Two", "Tres", "Cuatro" };
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    make_the_other_players_album("Test Disc");
    /* When track one is unreadable, stop either before or after the first replacement. */
    static const unsigned stops[] = { 1, 2, 3, 4, 2, 3 };
    for (unsigned i = 0; i < sizeof(stops) / sizeof(stops[0]); i++) {
        bool keeps = i >= 4;
        setUp();
        s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", old, NULL, 4);
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 4);
        if (keeps) ruin(0, 0);
        stop_in_song(stops[i], true);
        copy_theirs_over("Test Disc", "*");
        TEST_ASSERT_EQUAL(keeps ? RIP_PARTLY : RIP_DONE, rip(false));
        check_theirs("Test Disc");
        check_disc("/Music/Someone/Test Disc (2)");
        TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc (2)"));
        TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
    }
}

/* Song three can't be read, so its old copy moves to the new album last of all. */
static void test_the_album_is_copied_over_before_a_kept_song_moves(void) {
    make_the_other_players_album("New Disc");
    for (unsigned cut = 8; cut <= 10; cut++) {
        start_copy(true);
        ruin(0, 2);
        s_steps = 0;
        s_cut_before = cut;
        s_host.files.rename = rename_until_cut;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
        restore_cut_card();
        copy_theirs_over("New Disc", "*");
        TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
        TEST_ASSERT_EQUAL_STRING("Song 3 can't be read. Old copy kept.", s_last.message);
        check_theirs("New Disc");
        check_disc("/Music/Someone/New Disc (2)");
        TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
    }
}

/* The original of song two is read-only, so the song is in both albums when theirs is copied over. */
static void test_the_album_is_copied_over_with_an_original_left(void) {
    make_the_other_players_album("New Disc");
    start_copy(true);
    s_host.files.remove = protect_song_two;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    copy_theirs_over("New Disc", "*");
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    check_theirs("New Disc");
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("New Disc");
    check_disc("/Music/Someone/New Disc (2)");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));

    /* It is the only copy we have, so it stays until there is another. */
    start_copy(true);
    s_host.files.remove = protect_song_two;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    s_host.files = PosixFiles(&s_card);
    copy_theirs_over("New Disc", "*");
    ruin(0, 1);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL_STRING("Song 2 can't be read. Old copy kept.", s_last.message);
    check_theirs("New Disc");
    check_disc("/Music/Someone/New Disc (2)");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
}

static void test_a_restored_original_keeps_its_measurements(void) {
    make_the_other_players_album("New Disc");
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 2600, .count = 5, .unreadable = true };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    RippedTrack original = s_ripper.track[1];
    Heard before = listen(original.path);
    TEST_ASSERT_EQUAL(6, s_last.doubtful);
    s_drive.scratches = 0;
    names_during_cut("New Disc", "One");
    s_host.files.remove = protect_song_two;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    s_host.files = PosixFiles(&s_card);
    copy_theirs_over("New Disc", "*");
    ruin(0, 1);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL_STRING("Song 2 can't be read. Old copy kept.", s_last.message);
    TEST_ASSERT_EQUAL(6, s_last.doubtful);
    const RippedTrack *kept = &s_ripper.track[1];
    TEST_ASSERT_EQUAL_HEX32(original.crc, kept->crc);
    TEST_ASSERT_EQUAL_HEX32(original.v1, kept->v1);
    TEST_ASSERT_EQUAL_HEX32(original.v2, kept->v2);
    TEST_ASSERT_EQUAL(original.peak, kept->peak);
    TEST_ASSERT_EQUAL(original.blocks, kept->blocks);
    TEST_ASSERT_FLOAT_WITHIN(0.01f, original.lufs, kept->lufs);
    TEST_ASSERT_EQUAL(1, kept->report.spots);
    TEST_ASSERT_EQUAL(99, kept->report.spot[0].first);
    TEST_ASSERT_EQUAL(6, kept->report.spot[0].count);
    Heard after = listen("/Music/Someone/New Disc (2)/02 Two.flac");
    TEST_ASSERT_EQUAL_size_t(before.size, after.size);
    TEST_ASSERT_EQUAL_MEMORY(before.pcm, after.pcm, before.size);
    free(before.pcm), free(after.pcm);
    check_theirs("New Disc");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
}

/* Not one song can be read any more, and the first one was only in the folder that is theirs now. */
static void test_the_album_is_copied_over_and_the_disc_gets_dirty(void) {
    make_the_other_players_album("New Disc");
    for (unsigned song = 1; song <= 4; song++) {
        start_copy(true);
        stop_in_song(song, true);
        copy_theirs_over("New Disc", "*");
        for (unsigned i = 0; i < 4; i++) ruin(i, i);
        for (unsigned i = 0; i < 2; i++) {
            TEST_ASSERT_EQUAL(song == 1 && i ? RIP_ALREADY_THERE : RIP_UNREADABLE, rip(false)); /* the old album is whole */
            check_theirs("New Disc");
            TEST_ASSERT_EQUAL(5 - song, files_in("/Music/Someone/Test Disc"));
        }
        s_drive.scratches = 0;
        TEST_ASSERT_EQUAL(song == 1 ? RIP_ALREADY_THERE : RIP_PARTLY, rip(false));
        check_theirs("New Disc");
        check_disc(song == 1 ? "/Music/Someone/Test Disc" : "/Music/Someone/New Disc (2)");
        TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    }

    /* The same, but the songs that were kept are in that folder too, under their old names. */
    static const char *const old[] = { "Uno", "Dos", "Tres", "Cuatro" };
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    make_the_other_players_album("Test Disc");
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", old, NULL, 4);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 4);
    stop_in_song(2, true);
    copy_theirs_over("Test Disc", "*");
    for (unsigned i = 0; i < 4; i++) ruin(i, i);
    for (unsigned i = 0; i < 2; i++) {
        TEST_ASSERT_EQUAL(RIP_UNREADABLE, rip(false));
        TEST_ASSERT_EQUAL(4 + 3, files_in("/Music/Someone/Test Disc"));
    }
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    check_theirs("Test Disc");
    check_disc("/Music/Someone/Test Disc (2)");
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
}

/* A kept song whose original can't go is taken back. If the card goes away before that, it is still ours. */
static void remove_neither(void *context, const char *path) {
    if (!strstr(path, "/02 Two.flac")) PosixFiles(&s_card).remove(context, path);
}

static void test_a_kept_song_that_was_not_taken_back(void) {
    start_copy(true);
    ruin(0, 1);
    s_host.files.remove = remove_neither;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/New Disc"));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/New Disc");
}

/* The card doesn't always answer. That doesn't make our own album somebody else's. */
static FileRelation can_not_compare(void *context, const char *one, const char *other) {
    (void)context, (void)one, (void)other;
    return FILES_UNKNOWN;
}

static bool s_answers;
static FileStatus identify_the_second_time(void *context, const char *path, uint64_t *id) {
    if (!s_answers && strcmp(path, "/Music/Someone/Test Disc/04 Four.flac") == 0) {
        s_answers = true;
        return FILE_UNKNOWN;
    }
    return PosixFiles(&s_card).identify(context, path, id);
}

static void test_no_answer_about_whose_album_it_is(void) {
    static const char *const old[] = { "Uno", "Dos", "Tres", "Cuatro" };
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    make_the_other_players_album("Test Disc");
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", old, NULL, 4);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", titles, NULL, 4);
    stop_in_song(2, true);
    copy_theirs_over("Test Disc", "*");
    s_host.files.compare = can_not_compare;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_theirs("Test Disc");
    check_disc("/Music/Someone/Test Disc (2)");

    /* Here the last song got its name just before the card went away. */
    setUp();
    s_steps = 0;
    s_cut_before = 9;
    s_host.files.rename = rename_until_cut;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    restore_cut_card();
    s_answers = false;
    s_host.files.identify = identify_the_second_time;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_TRUE(s_answers);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/Test Disc");
}

/* If one of their songs can't be read just now, that says nothing about whose it is. */
static void test_read_error_checking_the_album_that_was_copied_over(void) {
    static const char *const songs[] = { "01 One", "02 Two", "03 Three", "04 Four" };
    char path[96];
    make_the_other_players_album("Test Disc");
    for (unsigned i = 0; i < 8; i++) {
        setUp();
        if (i < 4) stop_in_song(1, false); /* else there is no log */
        copy_theirs_over("Test Disc", "*");
        snprintf(path, sizeof(path), "/Music/Someone/Test Disc/%s.flac", songs[i % 4u]);
        s_unreadable_path = path;
        s_read_failed = false;
        s_host.files.open = watch_read;
        s_host.files.read = fail_one_read;
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
        TEST_ASSERT_TRUE(s_read_failed);
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        s_host.files = PosixFiles(&s_card);
        TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        check_theirs("Test Disc");
    }
}

static const char *s_lost_path, *s_leftover;
static DockFile *s_lost;
static bool s_let_go;

static DockFile *open_lost(void *context, const char *path, bool write) {
    DockFile *file = PosixFiles(&s_card).open(context, path, write);
    if (s_lost_path && strcmp(path, s_lost_path) == 0) {
        if (file && write) s_lost_path = NULL; /* the new file at this name is readable */
        s_lost = write ? NULL : file;
    } else if (file == s_lost) s_lost = NULL; /* that one was closed */
    return file;
}

static bool read_lost(DockFile *file, void *data, size_t size, size_t *got) {
    *got = 0;
    return file != s_lost && PosixFiles(&s_card).read(file, data, size, got);
}

static bool let_go(void *context, const char *path) {
    s_let_go = s_let_go || strcmp(path, s_leftover) == 0;
    return PosixFiles(&s_card).detach(context, path);
}

/* A leftover might share its data with a song, or be the only one there is. If that can't be found
 * out, the copy stops until somebody insists, and even then the data isn't freed. */
static void test_a_leftover_that_can_never_be_checked(void) {
    char log[PATH_ROOM], command[512];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    snprintf(log, sizeof(log), LOG_FOLDER "/%s.txt", s_ripper.ids.musicbrainz);
    const struct { const char *leftover, *made_from, *lost; } cases[] = {
        { LOG_FOLDER "/copying.tmp", FIRST_SONG, LOG_FOLDER "/copying.tmp" },
        { LOG_FOLDER "/new.tmp", log, LOG_FOLDER "/new.tmp" },
        { LOG_FOLDER "/copying.tmp", FIRST_SONG, log },
    };
    for (unsigned i = 0; i < 3; i++) {
        snprintf(command, sizeof(command), "cp 'card_stopped%s' 'card_stopped%s'", cases[i].made_from, cases[i].leftover);
        run_shell(command);
        s_leftover = cases[i].leftover, s_lost_path = cases[i].lost, s_lost = NULL, s_let_go = false;
        s_host.files.open = open_lost, s_host.files.read = read_lost, s_host.files.detach = let_go;
        RipResult first = rip(false);
        bool still_there = s_host.files.exists(&s_card, s_leftover), let_go_at_once = s_let_go;
        RipResult second = rip(true);
        s_host.files = PosixFiles(&s_card);
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, first);
        TEST_ASSERT_TRUE(still_there);
        TEST_ASSERT_FALSE(let_go_at_once);
        TEST_ASSERT_TRUE(s_let_go);
        TEST_ASSERT_FALSE(s_host.files.exists(&s_card, s_leftover));
        TEST_ASSERT_EQUAL(cases[i].lost == log ? RIP_CARD_FAILED : RIP_DONE, second); /* it can't do without the log */
        check_disc("/Music/Someone/Test Disc");
    }
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
}

/* The damage may have taken the line that says where the leftover was going. */
static void test_a_leftover_with_a_damaged_log(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    char command[512];
    snprintf(command, sizeof(command), "cp 'card_stopped%s' card_stopped" LOG_FOLDER "/copying.tmp", FIRST_SONG);
    run_shell(command);
    run_shell("perl -i -pe 'print \"\\0\" x 512, \"\\n\" if /^track 2/' card_stopped/.nuno/rips/*.txt");
    s_leftover = LOG_FOLDER "/copying.tmp", s_let_go = false;
    s_host.files.detach = let_go;
    TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
    TEST_ASSERT_TRUE(s_let_go);
    TEST_ASSERT_FALSE(s_host.files.exists(&s_card, s_leftover));
}

/* Trying again cannot help here, unlike after a failed read. */
static void test_a_damaged_spot_in_the_log(void) {
    static const struct { const char *change; bool lost_a_song; } damage[] = {
        { "print \"x\" x 3000, \"\\n\" if /^track 2/", false },
        { "print \"\\0\" x 3000, \"\\n\" if /^track 2/", false },
        { "s/^track 2.*\\n/\"\\0\" x 3000/e", true },
        { "s/^track 2.*\\n/\"\\xFF\" x 512/e", true },
        { "s/^track 2.*\\n/\"\\0\" x 300/e", true },
        { "s/^track 2.*\\n/\"x\" x 3000/e", true },
        { "$_ = \"\\0\" x length", true },
    };
    char command[256];
    for (unsigned i = 0; i < sizeof(damage) / sizeof(damage[0]); i++) {
        setUp();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        uint32_t before = crc_of_file(FIRST_SONG);
        snprintf(command, sizeof(command), "perl -i -pe '%s' card_stopped/.nuno/rips/*.txt", damage[i].change);
        run_shell(command);
        TEST_ASSERT_EQUAL_MESSAGE(RIP_ALREADY_THERE, rip(false), damage[i].change);
        TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
        if (!damage[i].lost_a_song) continue;
        /* It could be anybody's, so it stays, also if the album isn't whole. */
        for (unsigned whole = 0; whole < 2; whole++) {
            if (!whole) TEST_ASSERT_EQUAL(0, unlink("card_stopped/Music/Someone/Test Disc/04 Four.flac"));
            TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, rip(whole), damage[i].change);
            TEST_ASSERT_EQUAL(RIP_ALREADY_THERE, rip(false));
            TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(FIRST_SONG));
            check_disc("/Music/Someone/Test Disc (2)");
            TEST_ASSERT_EQUAL(3 + whole, files_in("/Music/Someone/Test Disc"));
            if (whole) break;
            setUp();
            TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
            run_shell(command);
        }
    }
}

/* The reader takes in this much at a time. What follows in the same line is not a line. */
static void test_the_end_of_a_line_that_is_too_long(void) {
    char command[256];
    s_host.report = stop_at_song_two;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(false));
    s_host.report = report;
    snprintf(command, sizeof(command), "for f in card_stopped/.nuno/rips/*.txt; do perl -e 'print \"x\" x %u, \"folder /Music/Wrong\\n\"' >> \"$f\"; done",
             TOC_MAX_TRACKS * 12u + 1u + 3u + 11u + 1u);
    run_shell(command);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music"));
    check_disc("/Music/Someone/Test Disc");
}

/* A forced copy has replaced some songs. The rest get the names it began with too, not
 * those of their old files, and nothing from a later lookup. */
static void test_the_rest_of_a_forced_copy_keeps_its_names(void) {
    static const char *const uno[] = { "Uno", "Dos", "Tres", "Cuatro" }, *const later[] = { "I", "II", "III", "IV" };
    static const char *const guests[] = { "Guest", "Guest", "Guest", "Guest" };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    unsigned all = s_reports;
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", uno, NULL, 4);
    s_stop_at = all / 2u;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(true));
    s_stop_at = 0;
    TEST_ASSERT_TRUE(s_host.files.exists(s_host.files.context, "/Music/Someone/New Disc/01 Uno.flac"));
    TEST_ASSERT_FALSE(s_host.files.exists(s_host.files.context, "/Music/Someone/New Disc/04 Cuatro.flac"));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Later Disc", "Someone", later, guests, 4);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/New Disc"));
    Heard last = listen("/Music/Someone/New Disc/04 Cuatro.flac");
    TEST_ASSERT_NOT_NULL(strstr(last.tags, "TITLE=Cuatro\n"));
    TEST_ASSERT_NOT_NULL(strstr(last.tags, "ARTIST=Someone\n"));
    TEST_ASSERT_NULL(strstr(last.tags, "Guest"));
    free(last.pcm);
}

/* A song that cannot be read again has to move to the album's new folder, but something
 * else has turned up there. */
static void test_a_kept_song_does_not_replace_a_strangers_file(void) {
    static const char *const titles[] = { "One", "Two", "Three", "Four" };
    char contents[32];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "New Disc", "Someone", titles, NULL, 4);
    ruin(0, 1);
    s_put_in_the_way = "/Music/Someone/New Disc/02 Two.flac";
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
    TEST_ASSERT_NULL(s_put_in_the_way);
    slurp("/Music/Someone/New Disc/02 Two.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
    check_track("/Music/Someone/Test Disc/02 Two.flac", 1);

    TEST_ASSERT_EQUAL(0, unlink("card_unread/Music/Someone/New Disc/02 Two.flac"));
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_EQUAL(1, files_in("/Music/Someone"));
    check_disc("/Music/Someone/New Disc");
}

/* The log says that a song has left this file, but by now it is something else. */
static void test_a_file_left_behind_must_be_the_song(void) {
    static const char *const lines[] = {
        "moved 1 file /Music/Someone/Mine/01 Mine.flac",             /* a stranger's */
        "moved 1 file /Music/Someone/Test Disc/02 Two.flac",         /* another song */
        "moved 2 file /Music/Someone/Test Disc/02 Two.flac",         /* the only copy */
        "moved 4000000000 file /Music/Someone/Test Disc/03 Three.flac", /* no such song */
        "moved 3 file /Music/Someone/Gone/03 Three.flac",            /* it went, but its folder did not */
    };
    char command[400], contents[32];
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    run_shell("cd card_unread/Music/Someone && mkdir Mine Gone && printf original > 'Mine/01 Mine.flac'");
    for (unsigned i = 0; i < sizeof(lines) / sizeof(*lines); i++) {
        snprintf(command, sizeof(command), "sed -i.old 's#^complete#%s#' card_unread/.nuno/rips/*.txt", lines[i]);
        run_shell(command);
        TEST_ASSERT_EQUAL_MESSAGE(RIP_DONE, rip(false), lines[i]);
        slurp("/Music/Someone/Mine/01 Mine.flac", contents, sizeof(contents));
        TEST_ASSERT_EQUAL_STRING_MESSAGE("original", contents, lines[i]);
        TEST_ASSERT_EQUAL_MESSAGE(4, files_in("/Music/Someone/Test Disc"), lines[i]);
        check_disc("/Music/Someone/Test Disc");
    }
    TEST_ASSERT_EQUAL(2, files_in("/Music/Someone"));
}

static void test_legacy_previous_paths_are_verified_and_retired(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(0, unlink("card_unread/Music/Someone/Test Disc/03 Three.flac"));
    run_shell("cd card_unread && mv 'Music/Someone/Test Disc/02 Two.flac' 'Music/Someone/Test Disc/02 Old.flac' && "
              "sed -i.old -E 's#^track 2 .* file .*#previous 2 file /Music/Someone/Test Disc/02 Old.flac#; "
              "s#^track 3 .* file .*#previous 3 file /Music/Someone/Test Disc/04 Four.flac#; /^complete/d' .nuno/rips/*.txt");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    TEST_ASSERT_FALSE(s_host.files.exists(s_host.files.context, "/Music/Someone/Test Disc/02 Old.flac"));
    check_disc("/Music/Someone/Test Disc"); /* track 3 could not claim track 4 */
}

/* --- Whose file is it? --- */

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
        TEST_ASSERT_EQUAL_MESSAGE(files[i].ours, FlacWriter_IsTrack(io, "/a.flac", "THEDISC", 2u), files[i].disc ? files[i].disc : files[i].number);
    }
}

static void test_music_of_another_disc_or_track_is_left_alone(void) {
    static const char path[] = "/Music/Someone/Test Disc/02 Two.flac";
    for (unsigned what = 0; what < 2; what++) {
        setUp();
        TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
        if (what == 0) { /* real music from another disc, under a name that our log has */
            char ours[64], other[64];
            snprintf(ours, sizeof(ours), "MUSICBRAINZ_DISCID=%s", s_ripper.ids.musicbrainz);
            snprintf(other, sizeof(other), "MUSICBRAINZ_DISCID=%s", s_ripper.ids.musicbrainz);
            other[19] = other[19] == 'x' ? 'y' : 'x';
            edit_file(path, ours, other);
        } else {         /* or another song from this one */
            edit_file(path, "TRACKNUMBER=2", "TRACKNUMBER=7");
        }
        uint32_t before = crc_of_file(path);
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(true));
        TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(path));
        TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
        TEST_ASSERT_EQUAL_HEX32(before, crc_of_file(path));
    }
}

static void test_a_file_that_turns_up_while_copying(void) {
    char contents[32];
    s_put_in_the_way = "/Music/Someone/Test Disc/03 Three.flac";
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_NULL(s_put_in_the_way);
    slurp("/Music/Someone/Test Disc/03 Three.flac", contents, sizeof(contents));
    TEST_ASSERT_EQUAL_STRING("original", contents);
    TEST_ASSERT_EQUAL(3, files_in("/Music/Someone/Test Disc")); /* and nothing half done */
}

static void test_other_names_and_an_interruption_leave_no_old_files(void) {
    static const char *const other[] = { "Uno", "Dos", "Tres", "Cuatro" };
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    unsigned all = s_reports;
    char log[8192];
    s_drive.cd_text_size = SimDrive_MakeCdText(s_text, sizeof(s_text), "Test Disc", "Someone", other, NULL, 4);
    s_stop_at = all / 2u;
    TEST_ASSERT_EQUAL(RIP_STOPPED, rip(true));
    s_stop_at = 0;
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    read_log_of_disc(log);
    TEST_ASSERT_NOT_NULL(strstr(log, "\ntrack 1 "));
    TEST_ASSERT_NOT_NULL(strstr(log, "\nprevious 4 "));
    /* If that song can't be read now, the figures of its first copy are still known. */
    ruin(0, 3);
    TEST_ASSERT_EQUAL(RIP_PARTLY, rip(false));
    TEST_ASSERT_TRUE(s_host.files.exists(s_host.files.context, "/Music/Someone/Test Disc/04 Four.flac"));
    TEST_ASSERT_NOT_EQUAL(0, s_ripper.track[3].crc);
    s_drive.scratches = 0;
    TEST_ASSERT_EQUAL(RIP_DONE, rip(true));
    TEST_ASSERT_EQUAL(4, files_in("/Music/Someone/Test Disc"));
    check_track("/Music/Someone/Test Disc/01 Uno.flac", 0);
    check_track("/Music/Someone/Test Disc/04 Cuatro.flac", 3);
}

static void test_tags_that_another_program_took_away(void) {
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    edit_file("/Music/Someone/Test Disc/01 One.flac", "REPLAYGAIN_ALBUM_GAIN", "SOMETHING_ELSE_FOR_IT");
    unlink("card_unread/Music/Someone/Test Disc/02 Two.flac");
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false)); /* it can't be put right, but that is no reason to fail */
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

static bool sync_empty_only(DockFile *file) {
    return s_host.files.size(file) == 0u;
}

static void test_failed_checkpoint_stops_the_copy(void) {
    s_host.files.sync = sync_empty_only;
    TEST_ASSERT_EQUAL(RIP_CARD_FAILED, rip(false));
    TEST_ASSERT_FALSE(s_host.files.exists(s_host.files.context, LOG_FOLDER "/copying.tmp"));
    TEST_ASSERT_EQUAL(0, files_in("/Music/Someone/Test Disc"));
    s_host.files = PosixFiles(&s_card);
    TEST_ASSERT_EQUAL(RIP_DONE, rip(false));
    check_disc("/Music/Someone/Test Disc");
}

static void test_a_full_or_failing_card(void) {
    s_card.free_bytes = 10u * 1024u * 1024u;
    TEST_ASSERT_EQUAL(RIP_CARD_FULL, rip(false));
    TEST_ASSERT_EQUAL_STRING("The card is full", s_last.message);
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

/* In parts, so that they can run side by side. "faults" are slow ones, "cut" and "stopped"
 * are about copies that did not get to the end, "unread" about songs that cannot be read. */
int main(int count, char **arguments) {
    s_part = count > 1 ? arguments[1] : s_part;
    s_pcm = make_pcm(DISC);
    s_seen = malloc(READER_WINDOW * 4u);
    UNITY_BEGIN();
    if (strcmp(s_part, "faults") == 0) {
        RUN_TEST(test_failed_checkpoint_stops_the_copy);
        RUN_TEST(test_a_full_or_failing_card);
        RUN_TEST(test_a_drive_that_disappears);
    } else if (strcmp(s_part, "cut") == 0) {
        RUN_TEST(test_cut_short_anywhere);
    } else if (strcmp(s_part, "cut_kept") == 0) {
        RUN_TEST(test_cut_short_anywhere_with_a_kept_song);
    } else if (strcmp(s_part, "stopped") == 0) {
        RUN_TEST(test_another_disc_takes_the_folder_of_a_stopped_one);
        RUN_TEST(test_better_names_after_stopping_in_the_first_song);
        RUN_TEST(test_a_strangers_file_in_place_of_the_first_song);
        RUN_TEST(test_a_strangers_file_after_some_songs);
        RUN_TEST(test_a_first_copy_cut_after_its_first_song);
        RUN_TEST(test_read_error_checking_a_logged_song);
        RUN_TEST(test_read_error_checking_a_pending_song);
        RUN_TEST(test_read_error_checking_the_log);
        RUN_TEST(test_a_forced_copy_can_still_use_its_saved_names);
        RUN_TEST(test_a_cut_before_restoring_an_album_of_kept_songs);
        RUN_TEST(test_the_original_file_can_be_at_the_pending_path);
        RUN_TEST(test_interrupting_an_in_place_install);
        RUN_TEST(test_a_different_copy_in_place_of_a_pending_song);
        RUN_TEST(test_a_collision_after_stopping_an_in_place_copy);
        RUN_TEST(test_a_pending_song_the_drive_can_no_longer_read);
        RUN_TEST(test_a_pending_song_from_an_older_log);
        RUN_TEST(test_the_rest_of_a_forced_copy_keeps_its_names);
        RUN_TEST(test_a_leftover_that_can_never_be_checked);
        RUN_TEST(test_a_leftover_with_a_damaged_log);
        RUN_TEST(test_a_damaged_spot_in_the_log);
        RUN_TEST(test_the_end_of_a_line_that_is_too_long);
    } else if (strcmp(s_part, "ours") == 0) {
        RUN_TEST(test_tags_that_another_program_left);
        RUN_TEST(test_moving_a_song_with_uncounted_tags);
        RUN_TEST(test_moving_a_song_with_an_overlong_comment_block);
        RUN_TEST(test_duplicate_album_fields);
        RUN_TEST(test_album_fields_of_a_moved_song_fit_a_sector);
        RUN_TEST(test_a_cut_inside_an_album_field_in_place);
        RUN_TEST(test_our_own_album_after_a_cut_while_tagging);
    } else if (strcmp(s_part, "copied") == 0) {
        RUN_TEST(test_replacing_a_song_with_strange_tags);
        RUN_TEST(test_replacing_a_kept_song_with_strange_tags);
        RUN_TEST(test_the_first_song_never_got_its_name);
        RUN_TEST(test_a_read_only_log_from_another_disc);
        RUN_TEST(test_a_short_write_cancelling_an_install);
        RUN_TEST(test_failed_lookup_then_pending_song_supplied);
        RUN_TEST(test_an_unrelated_file_reuses_the_pending_file_id);
        RUN_TEST(test_manual_song_after_move_rollback);
        RUN_TEST(test_supplied_song_after_final_log_cut);
        RUN_TEST(test_force_before_first_checkpointed_song);
        RUN_TEST(test_force_after_last_previous_song);
        RUN_TEST(test_the_album_is_copied_over_a_stopped_copy);
        RUN_TEST(test_the_album_is_copied_over_a_copy_that_was_cut);
        RUN_TEST(test_one_song_is_copied_over_a_stopped_copy);
        RUN_TEST(test_the_album_is_copied_over_with_an_older_log);
        RUN_TEST(test_songs_that_somebody_added);
        RUN_TEST(test_a_stopped_fresh_copy_of_an_album_that_somebody_completed);
        RUN_TEST(test_the_album_is_copied_over_old_names);
        RUN_TEST(test_the_album_is_copied_over_before_a_kept_song_moves);
        RUN_TEST(test_the_album_is_copied_over_with_an_original_left);
        RUN_TEST(test_a_restored_original_keeps_its_measurements);
        RUN_TEST(test_the_album_is_copied_over_and_the_disc_gets_dirty);
        RUN_TEST(test_a_kept_song_that_was_not_taken_back);
        RUN_TEST(test_no_answer_about_whose_album_it_is);
        RUN_TEST(test_read_error_checking_the_album_that_was_copied_over);
    } else if (strcmp(s_part, "unread") == 0) {
        RUN_TEST(test_a_wholly_lost_track_does_not_replace_good_audio);
        RUN_TEST(test_an_earlier_copy_keeps_its_doubts);
        RUN_TEST(test_a_lost_song_does_not_hold_up_the_others);
        RUN_TEST(test_nothing_can_be_read);
        RUN_TEST(test_a_late_song_gets_the_names_of_its_album);
        RUN_TEST(test_which_songs_are_missing);
        RUN_TEST(test_a_drive_that_falls_silent);
        RUN_TEST(test_a_restart_remembers_a_song_kept_from_before);
        RUN_TEST(test_a_fresh_song_waits_for_its_original_to_be_removed);
        RUN_TEST(test_old_folders_that_are_now_files_survive_cleanup);
        RUN_TEST(test_a_retained_song_can_finish_moving_after_a_card_error);
        RUN_TEST(test_somebodys_own_copy_is_left_alone);
        RUN_TEST(test_a_later_song_appears_during_the_cut);
        RUN_TEST(test_a_collision_during_the_cut_cannot_split_the_album);
        RUN_TEST(test_new_names_during_the_cut_cannot_strand_the_first_song);
        RUN_TEST(test_an_older_into_record_can_resume_the_first_song);
        RUN_TEST(test_a_kept_song_does_not_replace_a_strangers_file);
        RUN_TEST(test_a_file_left_behind_must_be_the_song);
        RUN_TEST(test_legacy_previous_paths_are_verified_and_retired);
        RUN_TEST(test_a_tracks_number_may_be_written_in_many_ways);
        RUN_TEST(test_music_of_another_disc_or_track_is_left_alone);
        RUN_TEST(test_a_file_that_turns_up_while_copying);
        RUN_TEST(test_other_names_and_an_interruption_leave_no_old_files);
        RUN_TEST(test_tags_that_another_program_took_away);
    } else {
        RUN_TEST(test_a_disc_from_start_to_finish);
        RUN_TEST(test_the_same_disc_again);
        RUN_TEST(test_names_given_by_a_person);
        RUN_TEST(test_carrying_on_after_an_interruption);
        RUN_TEST(test_damage);
        RUN_TEST(test_a_drive_that_refuses_read_cd);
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
