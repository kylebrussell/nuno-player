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
static ReaderSilences s_silences;

void setUp(void) {
    static const uint32_t start[] = { 0, 4000, DISC };
    load_disc(&s_drive, s_pcm, start, 2);
    memset(&s_reader, 0, sizeof(s_reader));
    memset(&s_silences, 0, sizeof(s_silences));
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
    s_reader.offset = s_drive.offset;
    s_reader.disc_end = s_drive.start[s_drive.tracks];
    s_reader.agree = 3;
    s_reader.attempts = 20;
    s_reader.twice = twice;
    s_reader.going_on = going_on;
    Reader_Track(&s_reader, start, sectors);
    if (s_reader.dead) return false;
    if (!Reader_Probe(&s_reader) && s_reader.trouble == MMC_GONE) return false;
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

/* In a track that starts at 0. */
static uint32_t wrong_between(uint32_t from, uint32_t to) {
    uint32_t wrong = 0;
    for (uint32_t i = from; i < to; i++) wrong += memcmp(s_out + i * 2352u, s_pcm + i * 2352u, 2352u) != 0;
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

static void test_a_dead_track_is_given_up_soon(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = 4000, .unreadable = true };
    for (unsigned twice = 0; twice < 2; twice++) {
        s_drive.busy_us = 0;
        TEST_ASSERT_FALSE(read_track(0, 4000, twice));
        TEST_ASSERT_TRUE(s_reader.dead);
        TEST_ASSERT_EQUAL(MMC_OK, s_reader.trouble);
        TEST_ASSERT_LESS_THAN(240, s_drive.busy_us / 1000000u); /* and not 4000 sectors, five times each */
    }
    /* The next track is a new start. */
    TEST_ASSERT_TRUE(read_track(4000, 1000, true));
    TEST_ASSERT_FALSE(s_reader.dead);
    TEST_ASSERT_EQUAL(0, wrong_sectors(4000, 1000));
}

static void test_padding_is_not_proof_of_a_readable_track(void) {
    s_drive.offset = -588; /* the first sector is entirely before the disc */
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = 4000, .unreadable = true };
    TEST_ASSERT_FALSE(read_track(0, 4000, true));
    TEST_ASSERT_TRUE(s_reader.dead);
    TEST_ASSERT_FALSE(s_reader.have_audio);
    TEST_ASSERT_LESS_THAN(120, s_drive.busy_us / 1000000u);
}

static void test_a_long_hole_does_not_take_for_ever(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 700, .count = 2500, .unreadable = true };
    for (unsigned twice = 0; twice < 2; twice++) {
        s_drive.busy_us = 0;
        TEST_ASSERT_TRUE(read_track(0, 4000, twice));
        TEST_ASSERT_LESS_THAN(600, s_drive.busy_us / 1000000u); /* it was more than three hours */
        TEST_ASSERT_EQUAL(2501, s_reader.report.lost); /* and yet not one more is lost for that */
        TEST_ASSERT_EQUAL(2501, s_reader.report.doubtful);
        TEST_ASSERT_EQUAL(1, s_reader.report.spots);
        TEST_ASSERT_EQUAL(0, wrong_between(0, 699));
        TEST_ASSERT_EQUAL(0, wrong_between(3200, 4000));
        for (uint32_t i = 700; i < 3200; i++) TEST_ASSERT_EACH_EQUAL_UINT8(0, s_out + i * 2352u, 2352);
    }
}

static void test_a_bad_start_is_not_a_dead_track(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = 300, .unreadable = true };
    TEST_ASSERT_TRUE(read_track(0, 4000, true));
    TEST_ASSERT_FALSE(s_reader.dead);
    TEST_ASSERT_EQUAL(300, s_reader.report.lost);
    TEST_ASSERT_EQUAL(0, wrong_between(300, 4000));
    /* Not one good sector where it looks for them: the few seconds that are left go with it. */
    s_drive.scratch[0].count = 3900;
    TEST_ASSERT_FALSE(read_track(0, 4000, true));
    TEST_ASSERT_TRUE(s_reader.dead);
}

/* Reads a track as often as it takes, with the drive back each time. */
static bool read_after_silences(uint32_t start, uint32_t sectors) {
    s_reader.silences = &s_silences;
    while (!read_track(start, sectors, true)) {
        if (s_reader.trouble != MMC_GONE) return false;
        TEST_ASSERT_LESS_THAN(READER_SILENCES, s_drive.timeouts);
        s_drive.gone = false;
    }
    return true;
}

static void test_a_slow_place_is_read_sector_by_sector(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 1000, .count = 60, .slow_ms = 2000 }; /* 46 s for 23 of them */
    TEST_ASSERT_TRUE(read_after_silences(0, 2000));
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
    TEST_ASSERT_EQUAL(0, s_reader.report.doubtful); /* nothing is lost by that */
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 2000));
    /* It is about that track only. */
    Reader_Track(&s_reader, 4000, 1000);
    TEST_ASSERT_FALSE(s_reader.singly);
}

static void test_cache_reads_avoid_slow_places_on_a_short_disc(void) {
    static const uint32_t start[] = { 0, 600, 1200, 2100 };
    load_disc(&s_drive, s_pcm, start, 3);
    s_drive.has_c2 = false;
    s_drive.scratches = 2;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = 40, .slow_ms = 2000 };
    s_drive.scratch[1] = (Scratch){ .first = 100, .count = 200, .wrong = 0.3 };
    TEST_ASSERT_TRUE(read_after_silences(0, 600));
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
    TEST_ASSERT_GREATER_THAN(30, s_reader.report.reread); /* the second pass did not come from memory */
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 600));

    /* If the far end fails too, seek a little way in from there. */
    s_drive.scratches = 3;
    s_drive.scratch[2] = (Scratch){ .first = 2080, .count = 1, .slow_ms = 60000 };
    TEST_ASSERT_TRUE(read_after_silences(0, 600));
    TEST_ASSERT_EQUAL(2, s_drive.timeouts);
    TEST_ASSERT_EQUAL(READER_NO_TRACK, s_silences.silence[1].track);
    TEST_ASSERT_GREATER_THAN(30, s_reader.report.reread);
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 600));
}

static void test_no_vote_from_memory_when_all_seeks_fail(void) {
    static const uint32_t start[] = { 0, 600, 2100 };
    load_disc(&s_drive, s_pcm, start, 2);
    s_drive.has_c2 = false;
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 600, .count = 1500, .unreadable = true };
    TEST_ASSERT_TRUE(read_track(0, 300, true));
    TEST_ASSERT_EQUAL(300, s_reader.report.doubtful);
    TEST_ASSERT_EQUAL(0, s_reader.report.lost);
}

static void test_a_sector_that_stops_the_drive_is_left_out(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 1000, .count = 1, .slow_ms = 60000 };
    TEST_ASSERT_TRUE(read_after_silences(0, 2000));
    TEST_ASSERT_EQUAL(2, s_drive.timeouts); /* once to find out, once more on its own */
    TEST_ASSERT_UINT32_WITHIN(1, READER_CHUNK, s_reader.report.lost);
    TEST_ASSERT_EQUAL(s_reader.report.lost, s_reader.report.doubtful);
    TEST_ASSERT_EQUAL(0, wrong_between(0, 999));
    TEST_ASSERT_EQUAL(0, wrong_between(1000 + READER_CHUNK, 2000));
}

static void test_patience_ends(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 500, .count = 1000, .slow_ms = 60000 };
    TEST_ASSERT_FALSE(read_after_silences(0, 2000));
    TEST_ASSERT_TRUE(s_reader.dead);
    TEST_ASSERT_EQUAL(READER_PATIENCE, s_drive.timeouts);
    TEST_ASSERT_TRUE(read_after_silences(4000, 1000));
}

/* To make the drive forget what it has in its memory, the reader goes a minute away. What
 * it finds there says nothing about the track that it is reading. */
static void test_a_bad_place_elsewhere_is_not_held_against_a_track(void) {
    s_drive.scratches = 2;
    s_drive.scratch[0] = (Scratch){ .first = 6000, .count = 1000, .slow_ms = 60000 };
    s_drive.scratch[1] = (Scratch){ .first = 1500, .count = 400, .wrong = 0.5 }; /* so it goes away often */
    TEST_ASSERT_TRUE(read_after_silences(0, 2000));
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
    TEST_ASSERT_EQUAL(READER_NO_TRACK, s_silences.silence[0].track);
    TEST_ASSERT_FALSE(s_reader.singly);
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 2000));

    /* Nor does it stay with a place that can't be read. */
    setUp();
    s_drive.scratches = 2;
    s_drive.scratch[0] = (Scratch){ .first = 5900, .count = 1000, .unreadable = true };
    s_drive.scratch[1] = (Scratch){ .first = 1500, .count = 400, .wrong = 0.5 };
    TEST_ASSERT_TRUE(read_track(0, 2000, true));
    TEST_ASSERT_GREATER_THAN(0, s_reader.away);
    TEST_ASSERT_EQUAL(0, wrong_sectors(0, 2000));
}

static void test_c2_is_not_judged_by_a_scratch(void) {
    s_drive.scratches = 1;
    s_drive.scratch[0] = (Scratch){ .first = 0, .count = 1, .unreadable = true };
    s_reader.drive = &s_drive.mmc;
    s_reader.silences = &s_silences;
    Reader_Track(&s_reader, 0, 4000);
    TEST_ASSERT_FALSE(Reader_Probe(&s_reader)); /* says nothing */
    TEST_ASSERT_EQUAL(MMC_OK, s_reader.trouble);
    Reader_Track(&s_reader, 4000, 1000);
    TEST_ASSERT_TRUE(Reader_Probe(&s_reader));
    TEST_ASSERT_TRUE(s_reader.c2);
    s_drive.has_c2 = false;
    TEST_ASSERT_TRUE(Reader_Probe(&s_reader));
    TEST_ASSERT_FALSE(s_reader.c2);
    /* If that very sector stops the drive, it is asked once. */
    s_drive.has_c2 = true;
    s_drive.scratch[0].slow_ms = 60000;
    Reader_Track(&s_reader, 0, 4000);
    TEST_ASSERT_FALSE(Reader_Probe(&s_reader));
    TEST_ASSERT_EQUAL(MMC_GONE, s_reader.trouble);
    s_drive.gone = false;
    Reader_Track(&s_reader, 0, 4000);
    TEST_ASSERT_FALSE(Reader_Probe(&s_reader));
    TEST_ASSERT_EQUAL(MMC_OK, s_reader.trouble);
    TEST_ASSERT_EQUAL(1, s_drive.timeouts);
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
    RUN_TEST(test_a_dead_track_is_given_up_soon);
    RUN_TEST(test_padding_is_not_proof_of_a_readable_track);
    RUN_TEST(test_a_long_hole_does_not_take_for_ever);
    RUN_TEST(test_a_bad_start_is_not_a_dead_track);
    RUN_TEST(test_a_slow_place_is_read_sector_by_sector);
    RUN_TEST(test_cache_reads_avoid_slow_places_on_a_short_disc);
    RUN_TEST(test_no_vote_from_memory_when_all_seeks_fail);
    RUN_TEST(test_a_sector_that_stops_the_drive_is_left_out);
    RUN_TEST(test_patience_ends);
    RUN_TEST(test_a_bad_place_elsewhere_is_not_held_against_a_track);
    RUN_TEST(test_c2_is_not_judged_by_a_scratch);
    int result = UNITY_END();
    free(s_pcm), free(s_out), free(s_seen);
    return result;
}
