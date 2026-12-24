/* Identifying a disc, naming it, and the sums over its audio. */
#include "album.h"
#include "checksum.h"
#include "flac_writer.h"
#include "loudness.h"
#include "names_db.h"
#include "offsets.h"
#include "posix_files.h"
#include "sim_drive.h"
#include "unity.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

void setUp(void) {}
void tearDown(void) {}

static Toc toc_of(unsigned tracks, const uint32_t *start, const bool *data) {
    static SimDrive drive;
    SimDrive_Init(&drive);
    drive.tracks = tracks;
    memcpy(drive.start, start, (tracks + 1u) * sizeof(*start));
    if (data) memcpy(drive.data, data, tracks * sizeof(*data));
    Toc toc;
    TEST_ASSERT_EQUAL(MMC_OK, Mmc_ReadToc(&drive.mmc, &toc));
    return toc;
}

static void test_sha1(void) {
    uint8_t digest[20];
    static const uint8_t abc[20] = { 0xa9, 0x99, 0x3e, 0x36, 0x47, 0x06, 0x81, 0x6a, 0xba, 0x3e, 0x25, 0x71, 0x78, 0x50, 0xc2, 0x6c, 0x9c, 0xd0, 0xd8, 0x9d };
    static const uint8_t two[20] = { 0x84, 0x98, 0x3e, 0x44, 0x1c, 0x3b, 0xd2, 0x6e, 0xba, 0xae, 0x4a, 0xa1, 0xf9, 0x51, 0x29, 0xe5, 0xe5, 0x46, 0x70, 0xf1 };
    Sha1((const uint8_t *)"abc", 3, digest);
    TEST_ASSERT_EQUAL_MEMORY(abc, digest, 20);
    Sha1((const uint8_t *)"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 56, digest);
    TEST_ASSERT_EQUAL_MEMORY(two, digest, 20);
}

/* The example in MusicBrainz's own description of the disc id. */
static void test_musicbrainz_example(void) {
    static const uint32_t start[] = { 0, 15213, 32164, 46442, 63264, 80339, 95312 };
    Toc toc = toc_of(6, start, NULL);
    DiscIds ids;
    Toc_Identify(&toc, &ids);
    TEST_ASSERT_EQUAL_STRING("49HHV7Eb8UKF3aQiNmu1GR8vKTY-", ids.musicbrainz);
    TEST_ASSERT_EQUAL_HEX32(0x3404f606u, ids.freedb); /* worked out separately */
    uint32_t sum = 0, weighted = 0;
    for (unsigned i = 0; i < 6; i++) sum += start[i], weighted += (start[i] ? start[i] : 1u) * (i + 1);
    TEST_ASSERT_EQUAL_UINT32(sum + 95312u, ids.accuraterip[0]);
    TEST_ASSERT_EQUAL_UINT32(weighted + 95312u * 7u, ids.accuraterip[1]);
}

static void test_a_data_session_is_not_music(void) {
    static const uint32_t start[] = { 0, 20000, 60000, 80000 };
    static const bool data[] = { false, false, true };
    Toc toc = toc_of(3, start, data);
    TEST_ASSERT_EQUAL(2, toc.audio_tracks);
    TEST_ASSERT_EQUAL_UINT32(60000u - 11400u, toc.audio_end);
    TEST_ASSERT_EQUAL_UINT32(60000u - 11400u - 20000u, toc.track[1].sectors);
    TEST_ASSERT_EQUAL_UINT32(0u, toc.track[2].sectors);

    /* MusicBrainz knows such a disc as if the data were not there. */
    DiscIds with, without;
    Toc_Identify(&toc, &with);
    static const uint32_t plain[] = { 0, 20000, 60000 - 11400 };
    Toc music = toc_of(2, plain, NULL);
    Toc_Identify(&music, &without);
    TEST_ASSERT_EQUAL_STRING(without.musicbrainz, with.musicbrainz);
}

static void test_damaged_contents_lists(void) {
    static const uint32_t start[] = { 0, 1000, 2000 };
    static SimDrive drive;
    SimDrive_Init(&drive);
    drive.tracks = 2;
    memcpy(drive.start, start, sizeof(start));
    uint8_t good[4 + 8 * 3], bad[sizeof(good)];
    const uint8_t cdb[12] = { 0x43 };
    TEST_ASSERT_EQUAL(MMC_OK, drive.mmc.command(drive.mmc.context, cdb, good, sizeof(good), false, 0));
    Toc toc;
    TEST_ASSERT_TRUE(Toc_Parse(&toc, good, sizeof(good)));
    for (size_t size = 0; size < sizeof(good); size++) TEST_ASSERT_FALSE(Toc_Parse(&toc, good, size));
    memcpy(bad, good, sizeof(bad)), bad[4 + 8 + 4] = 1; /* track 2 starts after the end */
    TEST_ASSERT_FALSE(Toc_Parse(&toc, bad, sizeof(bad)));
    memcpy(bad, good, sizeof(bad)), bad[4 + 8 + 2] = 5;
    TEST_ASSERT_FALSE(Toc_Parse(&toc, bad, sizeof(bad)));
    srand(1);
    for (unsigned n = 0; n < 20000; n++) {
        memcpy(bad, good, sizeof(bad));
        for (unsigned k = 0; k < 3; k++) bad[(unsigned)rand() % sizeof(bad)] = (uint8_t)rand();
        if (Toc_Parse(&toc, bad, sizeof(bad))) {
            DiscIds ids;
            Toc_Identify(&toc, &ids);
            TEST_ASSERT_EQUAL(28, strlen(ids.musicbrainz));
        }
    }
}

static void test_checksums(void) {
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, Crc32(0, "123456789", 9));
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, Crc32(Crc32(0, "1234", 4), "56789", 5));

    enum { SECTORS = 12 };
    uint8_t *pcm = malloc(SECTORS * SECTOR_BYTES);
    for (size_t i = 0; i < SECTORS * SECTOR_BYTES; i++) pcm[i] = (uint8_t)(i * 7919u >> 3);
    uint32_t v1 = 0, v2 = 0;
    for (uint32_t n = 5 * 588; n <= SECTORS * 588 - 5 * 588; n++) { /* a disc of one track */
        const uint8_t *p = pcm + (n - 1) * 4;
        uint64_t product = (uint64_t)(p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24) * n;
        v1 += (uint32_t)product;
        v2 += (uint32_t)(product & 0xFFFFFFFFu) + (uint32_t)(product >> 32);
    }
    AccurateRipSum sum;
    AccurateRip_Start(&sum, SECTORS, true, true);
    AccurateRip_Add(&sum, pcm, 1000);
    AccurateRip_Add(&sum, pcm + 4000, SECTORS * 588 - 1000);
    TEST_ASSERT_EQUAL_HEX32(v1, sum.v1);
    TEST_ASSERT_EQUAL_HEX32(v2, sum.v2);
    free(pcm);
}

static void test_the_sound_of_a_finished_song(void) {
    static FlacWriter writer;
    static uint8_t sound[SECTOR_BYTES];
    char path[] = "/tmp/nuno_song_XXXXXX", note[400] = "COMMENT=", sum[AUDIO_SUM_ROOM], other[AUDIO_SUM_ROOM];
    int fd = mkstemp(path);
    TEST_ASSERT_TRUE(fd >= 0);
    close(fd);
    PosixCard card = {0};
    DockFiles files = PosixFiles(&card);
    memset(note + 8, 'a', sizeof(note) - 9u);
    const char *tags[] = { note, "REPLAYGAIN_ALBUM_GAIN=+00.00 dB", "replaygain_album_peak=0.000000", NULL };
    TEST_ASSERT_TRUE(FlacWriter_Open(&writer, &files, path, SECTOR_SAMPLES, tags));
    TEST_ASSERT_TRUE(FlacWriter_Add(&writer, sound, SECTOR_SAMPLES));
    TEST_ASSERT_TRUE(FlacWriter_Close(&writer));
    TEST_ASSERT_EQUAL(TRACK_MATCH, FlacWriter_AudioSum(&files, path, sum));
    TEST_ASSERT_EQUAL_STRING("9e297efc7a522480ef89a4a7f39ce560", sum); /* 2352 zeros */

    /* Tags don't count, and can only be replaced by something as long. */
    TEST_ASSERT_TRUE(FlacWriter_PatchTag(&files, path, "REPLAYGAIN_ALBUM_GAIN", "-03.24 dB"));
    TEST_ASSERT_TRUE(FlacWriter_PatchTag(&files, path, "REPLAYGAIN_ALBUM_PEAK", "0.932123"));
    TEST_ASSERT_FALSE(FlacWriter_PatchTag(&files, path, "REPLAYGAIN_ALBUM_PEAK", "1.0"));
    TEST_ASSERT_FALSE(FlacWriter_PatchTag(&files, path, "REPLAYGAIN_TRACK_GAIN", "-03.24 dB"));
    TEST_ASSERT_EQUAL(TRACK_MATCH, FlacWriter_AudioSum(&files, path, other));
    TEST_ASSERT_EQUAL_STRING(sum, other);

    sound[0] = 1u;
    TEST_ASSERT_TRUE(FlacWriter_Open(&writer, &files, path, SECTOR_SAMPLES, tags));
    TEST_ASSERT_TRUE(FlacWriter_Add(&writer, sound, SECTOR_SAMPLES));
    TEST_ASSERT_TRUE(FlacWriter_Close(&writer));
    TEST_ASSERT_EQUAL(TRACK_MATCH, FlacWriter_AudioSum(&files, path, other));
    TEST_ASSERT_TRUE(strcmp(sum, other) != 0);
    TEST_ASSERT_EQUAL(0, truncate(path, 40)); /* cut short in the middle of it */
    TEST_ASSERT_EQUAL(TRACK_OTHER, FlacWriter_AudioSum(&files, path, other));
    TEST_ASSERT_EQUAL(0, truncate(path, 0));
    TEST_ASSERT_EQUAL(TRACK_OTHER, FlacWriter_AudioSum(&files, path, other));
    unlink(path);
    TEST_ASSERT_EQUAL(TRACK_OTHER, FlacWriter_AudioSum(&files, path, other));
}

static void test_replaygain_tag_values(void) {
    char gain[10], peak[9];
    Loudness_Format(-23.25f, 28672, gain, peak);
    TEST_ASSERT_EQUAL_STRING("+05.25 dB", gain);
    TEST_ASSERT_EQUAL_STRING("0.875000", peak);
    Loudness_Format(-16.001f, 32768, gain, peak);
    TEST_ASSERT_EQUAL_STRING("-02.00 dB", gain);
    TEST_ASSERT_EQUAL_STRING("1.000000", peak);
    Loudness_Format(-70.0f, 1, gain, peak);
    TEST_ASSERT_EQUAL_STRING("+00.00 dB", gain);
    TEST_ASSERT_EQUAL_STRING("0.000031", peak);
}

/* EBU Tech 3341, case 1: a 1 kHz sine at -23 dBFS in both channels is -23 LUFS. */
static void test_loudness(void) {
    static LoudnessHistogram heard, both;
    Loudness meter;
    static int16_t block[588 * 2];
    Loudness_Start(&meter, &heard);
    for (unsigned n = 0; n < 75 * 20; n++) {
        for (unsigned i = 0; i < 588; i++) {
            double phase = 2 * 3.14159265358979 * 1000 * (n * 588.0 + i) / 44100.0;
            block[2 * i] = block[2 * i + 1] = (int16_t)lround(32768 * pow(10, -23 / 20.0) * sin(phase));
        }
        Loudness_Add(&meter, block, 588);
    }
    TEST_ASSERT_FLOAT_WITHIN(0.1f, -23.0f, Loudness_Of(&heard));
    TEST_ASSERT_INT_WITHIN(2, 2320, meter.peak);

    /* Silence between songs changes nothing. */
    memset(&both, 0, sizeof(both));
    Loudness_Merge(&both, &heard);
    memset(block, 0, sizeof(block));
    static LoudnessHistogram quiet;
    Loudness_Start(&meter, &quiet);
    for (unsigned n = 0; n < 750; n++) Loudness_Add(&meter, block, 588);
    TEST_ASSERT_TRUE(Loudness_Of(&quiet) <= -69.0f);
    Loudness_Merge(&both, &quiet);
    TEST_ASSERT_FLOAT_WITHIN(0.1f, -23.0f, Loudness_Of(&both));
}

static void test_cd_text(void) {
    static const uint32_t start[] = { 0, 1000, 2000, 3000 };
    static const char *const titles[] = { "Short", "A title that is much longer than one pack", "Caf\xe9" };
    static const char *const artists[] = { "The Band", "\t", "Someone Else" };
    static uint8_t text[4096];
    static Album album;
    Toc toc = toc_of(3, start, NULL);
    uint32_t size = SimDrive_MakeCdText(text, sizeof(text), "The Album", "The Band", titles, artists, 3);
    TEST_ASSERT_TRUE(Album_FromCdText(&album, &toc, text, size));
    TEST_ASSERT_EQUAL_STRING("The Album", album.title);
    TEST_ASSERT_EQUAL_STRING("The Band", album.artist);
    TEST_ASSERT_EQUAL_STRING("Short", album.track[0].title);
    TEST_ASSERT_EQUAL_STRING("A title that is much longer than one pack", album.track[1].title);
    TEST_ASSERT_EQUAL_STRING("Caf\xc3\xa9", album.track[2].title);
    TEST_ASSERT_EQUAL_STRING("", album.track[0].artist);
    TEST_ASSERT_EQUAL_STRING("", album.track[1].artist); /* a tab: the same as before */
    TEST_ASSERT_EQUAL_STRING("Someone Else", album.track[2].artist);

    TEST_ASSERT_FALSE(Album_FromCdText(&album, &toc, text, 4));
    srand(2);
    for (unsigned n = 0; n < 5000; n++) {
        static uint8_t bad[4096];
        memcpy(bad, text, size);
        for (unsigned k = 0; k < 6; k++) bad[(unsigned)rand() % size] = (uint8_t)rand();
        for (unsigned at = 4; at + 18 <= size; at += 18) bad[at + 16] = bad[at + 17] = 0; /* let them past the check */
        (void)Album_FromCdText(&album, &toc, bad, size);
    }
}

static void test_file_names(void) {
    static const uint32_t start[] = { 0, 1000, 2000 };
    static Album album;
    char path[PATH_ROOM];
    Toc toc = toc_of(2, start, NULL);
    memset(&album, 0, sizeof(album));
    strcpy(album.artist, "AC/DC");
    strcpy(album.title, "Who Made Who?...");
    strcpy(album.track[0].title, "Part 1: \"Intro\"");
    Album_Complete(&album, &toc);
    Album_Folder(&album, 1, path);
    TEST_ASSERT_EQUAL_STRING("/Music/AC-DC/Who Made Who", path);
    Album_Folder(&album, 2, path);
    TEST_ASSERT_EQUAL_STRING("/Music/AC-DC/Who Made Who (2)", path);
    Album_FileName(&album, &toc, 0, path);
    TEST_ASSERT_EQUAL_STRING("01 Part 1 - 'Intro'.flac", path);
    Album_FileName(&album, &toc, 1, path);
    TEST_ASSERT_EQUAL_STRING("02 Track 2.flac", path);
    album.disc = 2, album.discs = 3;
    Album_FileName(&album, &toc, 1, path);
    TEST_ASSERT_EQUAL_STRING("2-02 Track 2.flac", path);
    Album_Folder(&album, 1, path);
    TEST_ASSERT_EQUAL_STRING("/Music/AC-DC/Who Made Who (Disc 2)", path);
    Album_Folder(&album, 3, path);
    TEST_ASSERT_EQUAL_STRING("/Music/AC-DC/Who Made Who (Disc 2) (3)", path);
    album.disc = 1; /* the first one has no number, as nobody knows that there are more until they come */
    Album_Folder(&album, 1, path);
    TEST_ASSERT_EQUAL_STRING("/Music/AC-DC/Who Made Who", path);
    album.disc = album.discs = 0;

    strcpy(album.artist, "Aux"), strcpy(album.title, "...");
    Album_Folder(&album, 1, path);
    TEST_ASSERT_EQUAL_STRING("/Music/Aux_/_", path);

    /* Long names are cut between letters, not inside one. */
    for (unsigned i = 0; i < 60; i++) memcpy(album.title + 2 * i, "\xc3\xa9", 3);
    Album_Folder(&album, 1, path);
    TEST_ASSERT_EQUAL(strlen("/Music/Aux_/") + 80, strlen(path));
    Name_Copy(path, 6, "abcd\xc3\xa9", 6);
    TEST_ASSERT_EQUAL_STRING("abcd", path);
    Name_Copy(path, 20, "a\x01" "b\xff" "c \n", 7);
    TEST_ASSERT_EQUAL_STRING("abc", path);
}

static void test_offsets(void) {
    int32_t samples = 1;
    TEST_ASSERT_TRUE(Offset_Find(&(DriveIdentity){ .model = "DVDRAM GS40N" }, &samples));
    TEST_ASSERT_EQUAL(6, samples);
    TEST_ASSERT_TRUE(Offset_Find(&(DriveIdentity){ .model = "DVDRAM GU90N" }, &samples));
    TEST_ASSERT_EQUAL(102, samples);
    TEST_ASSERT_FALSE(Offset_Find(&(DriveIdentity){ .model = "SOMETHING ELSE" }, &samples));
    TEST_ASSERT_EQUAL(0, samples);
}

/* NUNO_DB is written by dock/tools/nuno_discs.py, so this checks both ends. */
static void test_names_database(void) {
    const char *folder = getenv("NUNO_DB");
    if (!folder || !folder[0]) {
        TEST_IGNORE_MESSAGE("set NUNO_DB to a card made by the disc tool's own test");
    }
    static PosixCard card;
    static Album album;
    snprintf(card.root, sizeof(card.root), "%s", folder);
    DockFiles files = PosixFiles(&card);
    static const uint32_t start[] = { 0, 15213, 32164, 46442, 63264, 80339, 95312 };
    Toc toc = toc_of(6, start, NULL);
    DiscIds ids;
    Toc_Identify(&toc, &ids);
    TEST_ASSERT_TRUE(NamesDb_Find(&files, &ids, &toc, &album));
    TEST_ASSERT_EQUAL(NAMES_DATABASE, album.source);
    TEST_ASSERT_EQUAL_STRING("Test Artist", album.artist);
    TEST_ASSERT_EQUAL_STRING("Test Album", album.title);
    TEST_ASSERT_EQUAL(1998, album.year);
    TEST_ASSERT_EQUAL_STRING("Sixth \xe2\x80\x93 Track", album.track[5].title);
    TEST_ASSERT_EQUAL_STRING("Guest", album.track[2].artist);
    ids.sha1[9] ^= 1;
    TEST_ASSERT_FALSE(NamesDb_Find(&files, &ids, &toc, &album));
}

/* A disc of a game: data first, then music. The database only has the music's names. */
static void test_names_of_a_disc_with_data(void) {
    static const uint32_t start[] = { 0, 9000, 20000, 33000 };
    static const bool data[] = { true, false, false };
    Toc toc = toc_of(3, start, data);
    DiscIds ids;
    Toc_Identify(&toc, &ids);

    static const char record[] = "\0\0\xc6\x07\0\0\x02\x01" "Artist\0Game\0\0Theme\0\0End\0Guest"; /* 1990, 2 tracks */
    uint8_t head[32] = "NUNONAME", entry[16];
    head[8] = 1, head[12] = 1;
    memcpy(entry, ids.sha1, 10), memset(entry + 10, 0, 6);
    uint32_t position = 32 + 65537 * 4 + 16;
    memcpy(entry + 10, &position, 4);

    char folder[] = "/tmp/nuno_names_XXXXXX", path[64];
    TEST_ASSERT_NOT_NULL(mkdtemp(folder));
    snprintf(path, sizeof(path), "%s/.nuno", folder);
    TEST_ASSERT_EQUAL(0, mkdir(path, 0755));
    snprintf(path, sizeof(path), "%s/.nuno/names.db", folder);
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    fwrite(head, 1, 32, file);
    for (uint32_t i = 0; i <= 65536; i++) {
        uint32_t below = i > ((uint32_t)ids.sha1[0] << 8 | ids.sha1[1]);
        fwrite(&below, 4, 1, file);
    }
    fwrite(entry, 1, 16, file);
    char sized[sizeof(record)];
    memcpy(sized, record, sizeof(record));
    sized[0] = (char)sizeof(record);
    fwrite(sized, 1, sizeof(sized), file);
    fclose(file);

    static PosixCard card;
    static Album album;
    snprintf(card.root, sizeof(card.root), "%s", folder);
    DockFiles files = PosixFiles(&card);
    bool found = NamesDb_Find(&files, &ids, &toc, &album);
    unlink(path);
    snprintf(path, sizeof(path), "%s/.nuno", folder);
    rmdir(path), rmdir(folder);

    TEST_ASSERT_TRUE(found);
    TEST_ASSERT_EQUAL_STRING("Game", album.title);
    TEST_ASSERT_EQUAL(1990, album.year);
    TEST_ASSERT_EQUAL_STRING("", album.track[0].title);
    TEST_ASSERT_EQUAL_STRING("Theme", album.track[1].title);
    TEST_ASSERT_EQUAL_STRING("", album.track[1].artist);
    TEST_ASSERT_EQUAL_STRING("End", album.track[2].title);
    TEST_ASSERT_EQUAL_STRING("Guest", album.track[2].artist);
}

/* A drive that answers TEST UNIT READY with "no disc", and then this about its tray. */
typedef struct {
    MmcResult result;
    uint8_t answer[8];
    uint8_t qualifier;
    unsigned asked;
} TrayDrive;

static MmcResult tray_command(void *context, const uint8_t cdb[12], void *data, uint32_t size, bool to_drive, uint32_t timeout_ms) {
    TrayDrive *drive = context;
    (void)to_drive, (void)timeout_ms;
    if (cdb[0] == 0x03) {
        memset(data, 0, size);
        ((uint8_t *)data)[2] = 2, ((uint8_t *)data)[12] = 0x3A, ((uint8_t *)data)[13] = drive->qualifier;
        return MMC_OK;
    }
    if (cdb[0] != 0x4A) return MMC_REFUSED;
    drive->asked++;
    TEST_ASSERT_EQUAL_HEX8(1, cdb[1]);    /* don't wait for something to happen */
    TEST_ASSERT_EQUAL_HEX8(0x10, cdb[4]); /* only about the disc */
    TEST_ASSERT_EQUAL(size, cdb[7] << 8 | cdb[8]);
    memcpy(data, drive->answer, size);
    return drive->result;
}

static void test_is_the_tray_open(void) {
    static const struct { TrayDrive drive; DiscState state; unsigned asked; const char *why; } cases[] = {
        { { MMC_OK, { 0, 6, 0x04, 0x10, 0, 1 }, 0, 0 }, DISC_TRAY_OPEN, 1, "open" },
        { { MMC_OK, { 0, 6, 0x04, 0x10, 3, 1 }, 1, 0 }, DISC_TRAY_OPEN, 1, "just opened" },
        { { MMC_OK, { 0, 6, 0x04, 0x10, 0, 0 }, 0, 0 }, DISC_NONE, 1, "empty" },
        { { MMC_OK, { 0, 6, 0x04, 0x10, 0, 2 }, 0, 0 }, DISC_NONE, 1, "a disc it has yet to find" },
        { { MMC_OK, { 0, 6, 0x84, 0x10, 0, 1 }, 0, 0 }, DISC_NONE, 1, "no such event" },
        { { MMC_OK, { 0, 6, 0x01, 0x10, 0, 1 }, 0, 0 }, DISC_NONE, 1, "about something else" },
        { { MMC_OK, { 0, 2, 0x04, 0x10, 0, 1 }, 0, 0 }, DISC_NONE, 1, "too short" },
        { { MMC_REFUSED, { 0, 6, 0x04, 0x10, 0, 1 }, 0, 0 }, DISC_NONE, 1, "refused" },
        { { MMC_GONE, { 0 }, 0, 0 }, DISC_DRIVE_GONE, 1, "no answer" },
        { { MMC_OK, { 0 }, 2, 0 }, DISC_TRAY_OPEN, 0, "it said so itself" },
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        TrayDrive tray = cases[i].drive;
        MmcDrive drive = { .command = tray_command, .context = &tray };
        DiscState state = Mmc_DiscState(&drive);
        TEST_ASSERT_EQUAL_MESSAGE(0, tray.asked, cases[i].why);
        if (state == DISC_NONE) state = Mmc_TrayState(&drive);
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].state, state, cases[i].why);
        TEST_ASSERT_EQUAL_MESSAGE(cases[i].asked, tray.asked, cases[i].why);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_sha1);
    RUN_TEST(test_musicbrainz_example);
    RUN_TEST(test_a_data_session_is_not_music);
    RUN_TEST(test_damaged_contents_lists);
    RUN_TEST(test_checksums);
    RUN_TEST(test_the_sound_of_a_finished_song);
    RUN_TEST(test_loudness);
    RUN_TEST(test_replaygain_tag_values);
    RUN_TEST(test_cd_text);
    RUN_TEST(test_file_names);
    RUN_TEST(test_offsets);
    RUN_TEST(test_is_the_tray_open);
    RUN_TEST(test_names_database);
    RUN_TEST(test_names_of_a_disc_with_data);
    return UNITY_END();
}
