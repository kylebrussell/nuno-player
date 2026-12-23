/* Does the reader give back exactly what is on the disc, whatever the drive does? */
#include "secure_reader.h"
#include "test_disc_pcm.h"
#include "unity.h"

#define DISC 9000u

static uint8_t *s_pcm, *s_out;
static uint32_t *s_seen;
static SimDrive s_drive;
static SecureReader s_reader;
static unsigned s_repairs;

void setUp(void) {
    static const uint32_t start[] = { 0, 4000, DISC };
    load_disc(&s_drive, s_pcm, start, 2);
    memset(&s_reader, 0, sizeof(s_reader));
    s_repairs = 0;
}
void tearDown(void) {}

static bool going_on(void *context, bool repairing) {
    (void)context;
    s_repairs += repairing;
    return true;
}

static bool read_track(uint32_t start, uint32_t sectors, bool twice) {
    s_reader.drive = &s_drive.mmc;
    s_reader.seen = s_seen;
    s_reader.offset = 6;
    s_reader.disc_end = DISC;
    s_reader.agree = 3;
    s_reader.attempts = 20;
    s_reader.twice = twice;
    s_reader.going_on = going_on;
    Reader_Probe(&s_reader, start);
    Reader_Track(&s_reader, start);
    if (twice && !Reader_Survey(&s_reader, start, sectors)) return false;
    if (!Reader_Begin(&s_reader, start)) return false;
    for (uint32_t at = 0; at < sectors; at += READER_CHUNK) {
        uint32_t count = sectors - at < READER_CHUNK ? sectors - at : READER_CHUNK;
        if (!Reader_Next(&s_reader, start, at, count, s_out + at * 2352u)) return false;
    }
    return true;
}

static uint32_t wrong_sectors(uint32_t start, uint32_t sectors) {
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < sectors; i++) {
        wrong += memcmp(s_out + i * 2352u, s_pcm + (start + i) * 2352u, 2352u) != 0;
    }
    return wrong;
}

static void test_a_clean_disc(void) {
    TEST_ASSERT_TRUE(read_track(0, 4000, true));
    TEST_ASSERT_TRUE(s_reader.c2);
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 4000));
    TEST_ASSERT_EQUAL(0, s_reader.report.reread);
    TEST_ASSERT_EQUAL(0, s_repairs);
}

static void test_offsets_either_way(void) {
    static const int32_t offsets[] = { 0, 6, 102, 588, 667, 1200, -6, -588, -1164 };
    for (unsigned n = 0; n < sizeof(offsets) / sizeof(offsets[0]); n++) {
        setUp();
        s_drive.offset = offsets[n];
        s_reader.drive = &s_drive.mmc;
        s_reader.seen = s_seen;
        s_reader.offset = offsets[n];
        s_reader.disc_end = DISC;
        s_reader.going_on = going_on;
        s_reader.c2 = true;
        /* The middle of the disc is exact; only its very edges cannot be reached. */
        for (uint32_t at = 0; at < 4000; at += READER_CHUNK) {
            uint32_t count = 4000 - at < READER_CHUNK ? 4000 - at : READER_CHUNK;
            TEST_ASSERT_TRUE(Reader_Next(&s_reader, 0, at, count, s_out + at * 2352u));
        }
        TEST_ASSERT_EQUAL(0, memcmp(s_out + 3 * 2352u, s_pcm + 3 * 2352u, 3997 * 2352u));
        if (offsets[n] >= 0) TEST_ASSERT_EQUAL(0, wrong_sectors(0, 4000));
        TEST_ASSERT_TRUE(Reader_Next(&s_reader, 4000, 4980, 20, s_out)); /* the end of the last track */
        TEST_ASSERT_EQUAL(0, memcmp(s_out, s_pcm + 8980u * 2352u, 17 * 2352u));
    }
}

static void test_scratches_that_the_drive_reports(void) {
    s_drive.scratches = 2;
    s_drive.scratch[0] = (Scratch){ .first = 500, .count = 200, .wrong = 0.4 };
    s_drive.scratch[1] = (Scratch){ .first = 3000, .count = 3, .wrong = 0.7 };
    TEST_ASSERT_TRUE(read_track(0, 4000, true));
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 4000));
    TEST_ASSERT_GREATER_THAN(60, s_reader.report.reread);
    TEST_ASSERT_EQUAL(0, s_reader.report.doubtful);
    TEST_ASSERT_GREATER_THAN(0, s_repairs);
}

static void test_scratches_that_it_keeps_quiet_about(void) {
    s_drive.has_c2 = false;
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 500, .count = 400, .wrong = 0.3 };
    TEST_ASSERT_TRUE(read_track(0, 4000, true));
    TEST_ASSERT_FALSE(s_reader.c2);
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 4000));
}

static void test_reading_once_trusts_the_drive(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 500, .count = 200, .wrong = 0.4 };
    TEST_ASSERT_TRUE(read_track(0, 4000, false));
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 4000));
    setUp();
    TEST_ASSERT_TRUE(read_track(0, 4000, false));
    TEST_ASSERT_LESS_THAN(4500, s_drive.sectors_read); /* a clean track is read just once */
}

static void test_short_tracks_are_not_checked_against_the_drives_memory(void) {
    s_drive.has_c2 = false;
    s_drive.memory = 900;
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 4000, .count = 300, .wrong = 0.3 };
    TEST_ASSERT_TRUE(read_track(4000, 300, true)); /* all of it fits in that memory */
    TEST_ASSERT_EQUAL(0, wrong_sectors(4000, 300));
    TEST_ASSERT_GREATER_THAN(50, s_reader.report.reread);
}

static void test_a_hole_is_silence_and_is_reported(void) {
    s_drive.scratches = 2;
    s_drive.scratch[0] = (Scratch){ .first = 1000, .count = 5, .unreadable = true };
    s_drive.scratch[1] = (Scratch){ .first = 2000, .count = 2, .wrong = 1.0 }; /* never twice the same */
    TEST_ASSERT_TRUE(read_track(0, 4000, true));
    /* The drive's offset makes the hole one sector longer. */
    TEST_ASSERT_EQUAL(6, s_reader.report.lost);
    TEST_ASSERT_UINT32_WITHIN(1, 8 + 1, s_reader.report.doubtful);
    TEST_ASSERT_EQUAL(2, s_reader.report.spots);
    TEST_ASSERT_EQUAL(999, s_reader.report.spot[0].first);
    TEST_ASSERT_EQUAL(6, s_reader.report.spot[0].count);
    TEST_ASSERT_UINT32_WITHIN(1, 2000, s_reader.report.spot[1].first);
    uint32_t wrong = wrong_sectors(0, 4000);
    TEST_ASSERT_LESS_OR_EQUAL(9, wrong);
    for (uint32_t i = 0; i < 2352; i++) TEST_ASSERT_EQUAL_HEX8(0, s_out[1002u * 2352u + i]);
}

static void test_many_kinds_of_luck(void) {
    for (unsigned seed = 0; seed < 40; seed++) {
        setUp();
        s_drive.epoch = seed * 1000u;
        s_drive.has_c2 = seed % 2u;
        s_drive.c2_misses = 0.2;
        s_drive.memory = seed % 3u ? 900 : 0;
        s_drive.scratches = 1;
        s_drive.scratch[0] = (Scratch){ .first = 200 + seed * 40, .count = 150, .wrong = 0.1 + 0.015 * seed };
        TEST_ASSERT_TRUE(read_track(0, 2500, true));
        /* Whatever it was not sure of, it says so. */
        TEST_ASSERT_LESS_OR_EQUAL(s_reader.report.doubtful, wrong_sectors(0, 2500));
    }
}

static void test_a_drive_that_disappears(void) {
    s_drive.gone_after = 2000;
    TEST_ASSERT_FALSE(read_track(0, 4000, true));
    TEST_ASSERT_EQUAL(MMC_GONE, s_reader.trouble);
}

int main(void) {
    s_pcm = make_pcm(DISC);
    s_out = malloc(DISC * 2352u);
    s_seen = malloc(READER_WINDOW * 4u);
    UNITY_BEGIN();
    RUN_TEST(test_a_clean_disc);
    RUN_TEST(test_offsets_either_way);
    RUN_TEST(test_scratches_that_the_drive_reports);
    RUN_TEST(test_scratches_that_it_keeps_quiet_about);
    RUN_TEST(test_reading_once_trusts_the_drive);
    RUN_TEST(test_short_tracks_are_not_checked_against_the_drives_memory);
    RUN_TEST(test_a_hole_is_silence_and_is_reported);
    RUN_TEST(test_many_kinds_of_luck);
    RUN_TEST(test_a_drive_that_disappears);
    int result = UNITY_END();
    free(s_pcm), free(s_out), free(s_seen);
    return result;
}
