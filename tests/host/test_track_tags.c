/* Genres, loudness, pictures and the tags of WAV, AIFF and M4A files. The rest is
 * in test_catalog.c. */
#include "make_m4a.h"
#include "make_tags.h"
#include "nuno/track_tags.h"

#include <math.h>

#define FILE_NAME "nuno_test_tags.tmp"

void setUp(void) {}
void tearDown(void) { remove(FILE_NAME); }

static TrackTags tags;

#define ASSERT_NEAR(expected, actual, error) \
    TEST_ASSERT_TRUE_MESSAGE(fabsf((actual) - (expected)) <= (error), #actual)

static void save_mp3(Id3 *tag) {
    Bytes out = {0};
    put_id3(&out, tag);
    put_silent_mp3(&out, 100u);
    save(FILE_NAME, &out);
}

static void read_mp3(Id3 *tag) {
    save_mp3(tag);
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    TEST_ASSERT_EQUAL_UINT32(3u, tags.seconds);
}

static void test_genre_and_composer(void) {
    static const struct { const char *written, *shown; } genres[] = {
        { "Rock", "Rock" }, { "17", "Rock" }, { "(17)", "Rock" }, { "(0)", "Blues" },
        { "(17)Krautrock", "Krautrock" }, { "(13)(17)", "Pop" }, { "(191)", "Psybient" },
        { "191", "Psybient" }, { "((I think)", "(I think)" }, { "80s", "80s" }, { "1977", "1977" },
        { "(RX)", "(RX)" }, { "8", "Jazz" }, { "(148)", "Abstract" }, { "", "" },
    };
    for (int version = 2; version <= 4; ++version) {
        for (size_t i = 0u; i < sizeof(genres) / sizeof(genres[0]); ++i) {
            Id3 tag = { .version = version };
            put_text_frame(&tag, "TCON", NULL, genres[i].written);
            put_text_frame(&tag, "TCOM", NULL, "Clara Schumann");
            read_mp3(&tag);
            TEST_ASSERT_EQUAL_STRING(genres[i].shown, tags.genre);
            TEST_ASSERT_EQUAL_STRING("Clara Schumann", tags.composer);
            TEST_ASSERT_FALSE(tags.has_gain);
        }
    }
    /* ID3v1 */
    Bytes out = {0};
    put_silent_mp3(&out, 100u);
    put_text(&out, "TAG");
    put(&out, (uint8_t[124]){0}, 124u);
    put_be(&out, 32u, 1u);
    save(FILE_NAME, &out);
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    TEST_ASSERT_EQUAL_STRING("Classical", tags.genre);
}

#define SOUND_CHECK \
    " 000003E8 000007D0 00001234 00004321 00000000 00000000 00004000 00006000 00000000 00000000"

static void test_loudness_in_id3(void) {
    for (int version = 2; version <= 4; ++version) {
        Id3 tag = { .version = version };
        put_text_frame(&tag, "COMM", "iTunNORM", SOUND_CHECK);
        read_mp3(&tag);
        TEST_ASSERT_TRUE(tags.has_gain);
        ASSERT_NEAR(-3.0103f, tags.gain_db, 0.0001f); /* the louder channel has 2000 */
        ASSERT_NEAR(0.75f, tags.peak, 0.0f);

        /* ReplayGain counts for more, wherever it is. */
        for (int first = 0; first < 2; ++first) {
            tag.version = version;
            if (first) {
                put_text_frame(&tag, "COMM", "iTunNORM", SOUND_CHECK);
            }
            put_text_frame(&tag, "TXXX", "replaygain_album_gain", "-1.00 dB");
            put_text_frame(&tag, "TXXX", "replaygain_track_gain", "-7.25 dB");
            put_text_frame(&tag, "TXXX", "REPLAYGAIN_TRACK_PEAK", "1.012345");
            if (!first) {
                put_text_frame(&tag, "COMM", "iTunNORM", SOUND_CHECK);
            }
            read_mp3(&tag);
            TEST_ASSERT_TRUE(tags.has_gain);
            ASSERT_NEAR(-7.25f, tags.gain_db, 0.0f);
            ASSERT_NEAR(1.012345f, tags.peak, 0.000001f);
        }
    }

    /* 16-bit text, as iTunes writes it too. */
    Id3 tag = { .version = 3 };
    Bytes body = {0};
    put_text(&body, "\1eng\xFF\xFE");
    for (const char *c = "iTunNORM"; *c; ++c) {
        put_le(&body, (uint8_t)*c, 2u);
    }
    put_le(&body, 0u, 2u);
    put_text(&body, "\xFF\xFE");
    for (const char *c = SOUND_CHECK; *c; ++c) {
        put_le(&body, (uint8_t)*c, 2u);
    }
    put_frame(&tag, "COMM", 0u, body.data, body.size);
    free(body.data);
    read_mp3(&tag);
    ASSERT_NEAR(-3.0103f, tags.gain_db, 0.0001f);
    ASSERT_NEAR(0.75f, tags.peak, 0.0f);
}

static void test_nonsense_for_loudness(void) {
    static const struct { const char *text; bool good; float gain; } values[] = {
        { "+3,5 dB", true, 3.5f }, { " .5", true, 0.5f }, { "-0", true, 0.0f }, { "1e30", true, 1.0f },
        { "99999999999999999999999999999999999999999999999", false, 0.0f }, { "-61", false, 0.0f },
        { "0.000000000000000000000000000000000000000000000000000001", true, 0.0f },
    };
    for (size_t i = 0u; i < sizeof(values) / sizeof(values[0]); ++i) {
        Id3 tag = { .version = 4 };
        put_text_frame(&tag, "TXXX", "REPLAYGAIN_TRACK_GAIN", values[i].text);
        put_text_frame(&tag, "COMM", "iTunNORM", " 00000000 00000000 XYZ");
        read_mp3(&tag);
        TEST_ASSERT_EQUAL(values[i].good, tags.has_gain);
        ASSERT_NEAR(values[i].gain, tags.gain_db, 0.0001f);
    }
}

static void write_tagged_flac(const uint8_t *front, const uint8_t *back, size_t size) {
    FLAC__StreamMetadata *blocks[4] = { FLAC__metadata_object_new(FLAC__METADATA_TYPE_VORBIS_COMMENT) };
    unsigned count = 1u;
    static const char *const comments[][2] = {
        { "Genre", "Post-Punk" }, { "COMPOSER", "Mia" }, { "replaygain_track_gain", "+1.50 dB" },
        { "REPLAYGAIN_TRACK_PEAK", "0.5" },
    };
    for (size_t i = 0u; i < sizeof(comments) / sizeof(comments[0]); ++i) {
        FLAC__StreamMetadata_VorbisComment_Entry entry;
        TEST_ASSERT_TRUE(FLAC__metadata_object_vorbiscomment_entry_from_name_value_pair(
            &entry, comments[i][0], comments[i][1]));
        TEST_ASSERT_TRUE(FLAC__metadata_object_vorbiscomment_append_comment(blocks[0], entry, false));
    }
    for (unsigned i = 0u; front && i < 2u; ++i) {
        FLAC__StreamMetadata *block = FLAC__metadata_object_new(FLAC__METADATA_TYPE_PICTURE);
        block->data.picture.type = i == 0u ? FLAC__STREAM_METADATA_PICTURE_TYPE_BACK_COVER
                                           : FLAC__STREAM_METADATA_PICTURE_TYPE_FRONT_COVER;
        FLAC__metadata_object_picture_set_mime_type(block, "image/jpeg", true);
        FLAC__metadata_object_picture_set_description(block, (FLAC__byte *)"text", true);
        FLAC__metadata_object_picture_set_data(block, (FLAC__byte *)(i == 0u ? back : front), (FLAC__uint32)size, true);
        blocks[count++] = block;
    }
    write_flac_file(FILE_NAME, 44100u, 16u, 2u, 88200u, blocks, count);
    while (count > 0u) {
        FLAC__metadata_object_delete(blocks[--count]);
    }
}

static void test_flac_comments(void) {
    write_tagged_flac(NULL, NULL, 0u);
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    TEST_ASSERT_EQUAL_STRING("Post-Punk", tags.genre);
    TEST_ASSERT_EQUAL_STRING("Mia", tags.composer);
    TEST_ASSERT_TRUE(tags.has_gain);
    ASSERT_NEAR(1.5f, tags.gain_db, 0.0f);
    ASSERT_NEAR(0.5f, tags.peak, 0.0f);
    TEST_ASSERT_EQUAL_UINT32(2u, tags.seconds);
}

/* Three seconds in 8-bit mono, with the given chunk before the audio. */
static void write_pcm(bool aiff, const Bytes *chunks) {
    Bytes out = {0};
    put_text(&out, aiff ? "FORM" : "RIFF");
    put_be(&out, 0u, 4u);
    put_text(&out, aiff ? "AIFFCOMM" : "WAVEfmt ");
    if (aiff) {
        put_be(&out, 18u, 4u); put_be(&out, 1u, 2u); put_be(&out, 24000u, 4u); put_be(&out, 8u, 2u);
        put_be(&out, 16383u + 12u, 2u); put_be(&out, 8000u << 19, 4u); put_be(&out, 0u, 4u);
    } else {
        put_le(&out, 16u, 4u); put_le(&out, 1u, 2u); put_le(&out, 1u, 2u); put_le(&out, 8000u, 4u);
        put_le(&out, 8000u, 4u); put_le(&out, 1u, 2u); put_le(&out, 8u, 2u);
    }
    put(&out, chunks->data, chunks->size);
    put_text(&out, aiff ? "SSND" : "data");
    aiff ? put_be(&out, 24008u, 4u) : put_le(&out, 24000u, 4u);
    uint8_t *audio = calloc(1u, 24008u);
    put(&out, audio, aiff ? 24008u : 24000u);
    free(audio);
    save(FILE_NAME, &out);
}

static void put_info(Bytes *out, const char *id, const char *text) {
    put_text(out, id); put_le(out, strlen(text) + 1u, 4u); put(out, text, strlen(text) + 1u);
    if ((strlen(text) + 1u) % 2u) {
        put_be(out, 0u, 1u);
    }
}

static void test_wav_and_aiff(void) {
    Bytes info = {0}, chunks = {0};
    put_info(&info, "INAM", "Caf\xC3\xA9"); /* UTF-8 */
    put_info(&info, "IART", "Bj\xF6rk");    /* Latin-1 */
    put_info(&info, "IPRD", "Album"); put_info(&info, "IGNR", "Pop"); put_info(&info, "ITRK", "7");
    put_text(&chunks, "LIST"); put_le(&chunks, info.size + 4u, 4u); put_text(&chunks, "INFO");
    put(&chunks, info.data, info.size);
    free(info.data);
    write_pcm(false, &chunks);
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    TEST_ASSERT_EQUAL_STRING("Café", tags.title);
    TEST_ASSERT_EQUAL_STRING("Björk", tags.artist);
    TEST_ASSERT_EQUAL_STRING("Album", tags.album);
    TEST_ASSERT_EQUAL_STRING("Pop", tags.genre);
    TEST_ASSERT_EQUAL_UINT16(7u, tags.track);
    TEST_ASSERT_EQUAL_UINT32(3u, tags.seconds);

    /* An ID3 tag in a chunk counts for more. */
    for (int aiff = 0; aiff < 2; ++aiff) {
        Id3 tag = { .version = 3 };
        Bytes id3 = {0};
        put_text_frame(&tag, "TIT2", NULL, "From ID3");
        put_id3(&id3, &tag);
        if (aiff) {
            chunks.size = 0u;
            put_text(&chunks, "NAME"); put_be(&chunks, 4u, 4u); put_text(&chunks, "Name");
            put_text(&chunks, "AUTH"); put_be(&chunks, 5u, 4u); put(&chunks, "Autho", 6u);
        }
        put_text(&chunks, aiff ? "ID3 " : "id3 ");
        aiff ? put_be(&chunks, id3.size, 4u) : put_le(&chunks, id3.size, 4u);
        put_be(&id3, 0u, id3.size % 2u);
        put(&chunks, id3.data, id3.size);
        free(id3.data);
        write_pcm(aiff, &chunks);
        TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
        TEST_ASSERT_EQUAL_STRING("From ID3", tags.title);
        TEST_ASSERT_EQUAL_STRING(aiff ? "Autho" : "Björk", tags.artist);
        TEST_ASSERT_EQUAL_UINT32(3u, tags.seconds);
    }
    free(chunks.data);
}

static void test_m4a(void) {
    Bytes ilst = {0};
    put_tag(&ilst, "\xA9nam", NULL, 1u, "Na\xC3\xAFve", 6u);
    put_tag(&ilst, "\xA9" "ART", NULL, 1u, "Artist", 6u);
    put_tag(&ilst, "aART", NULL, 1u, "Album Artist", 12u);
    put_tag(&ilst, "\xA9" "alb", NULL, 1u, "Album", 5u);
    put_tag(&ilst, "\xA9wrt", NULL, 1u, "Composer", 8u);
    put_tag(&ilst, "gnre", NULL, 0u, "\0\x12", 2u);
    put_tag(&ilst, "trkn", NULL, 0u, "\0\0\0\x05\0\x0C\0\0", 8u);
    put_tag(&ilst, "disk", NULL, 0u, "\0\0\0\x02\0\x02", 6u);
    put_tag(&ilst, "cpil", NULL, 21u, "\1", 1u);
    put_tag(&ilst, "----", "iTunNORM", 1u, SOUND_CHECK, strlen(SOUND_CHECK));
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_PLAIN, .rate = 44100u, .bits = 16u, .channels = 1u,
                                             .frames = 88200u, .packet_frames = 4096u, .tags = &ilst });
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    TEST_ASSERT_EQUAL_STRING("Naïve", tags.title);
    TEST_ASSERT_EQUAL_STRING("Artist", tags.artist);
    TEST_ASSERT_EQUAL_STRING("Album Artist", tags.album_artist);
    TEST_ASSERT_EQUAL_STRING("Album", tags.album);
    TEST_ASSERT_EQUAL_STRING("Composer", tags.composer);
    TEST_ASSERT_EQUAL_STRING("Rock", tags.genre);
    TEST_ASSERT_EQUAL_UINT16(5u, tags.track);
    TEST_ASSERT_EQUAL_UINT16(2u, tags.disc);
    TEST_ASSERT_TRUE(tags.compilation);
    TEST_ASSERT_EQUAL_UINT32(2u, tags.seconds);
    ASSERT_NEAR(-3.0103f, tags.gain_db, 0.0001f);

    put_tag(&ilst, "----", "replaygain_track_gain", 1u, "-2.00 dB", 8u);
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC, .tags = &ilst });
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    ASSERT_NEAR(-2.0f, tags.gain_db, 0.0f);
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC, .tags = &ilst, .sample_entry = "drms" });
    TEST_ASSERT_FALSE(TrackTags_Read(FILE_NAME, &tags));
    free(ilst.data);
}

/* --- Pictures ----------------------------------------------------------- */

#define PICTURE_SIZE 5000u
static uint8_t s_front[PICTURE_SIZE], s_back[PICTURE_SIZE];

/* Read what the file has at that place, like a decoder of pictures would. */
static void check_picture(bool unsynchronised) {
    TrackArtwork art;
    TEST_ASSERT_TRUE(TrackTags_FindArtwork(FILE_NAME, &art));
    TEST_ASSERT_EQUAL(unsynchronised, art.unsynchronised);
    FILE *file = fopen(FILE_NAME, "rb");
    TEST_ASSERT_NOT_NULL(file);
    fseek(file, (long)art.offset, SEEK_SET);
    size_t size = 0u;
    static uint8_t picture[2u * PICTURE_SIZE];
    int previous = 0;
    for (uint32_t i = 0u; i < art.size; ++i) {
        int c = fgetc(file);
        TEST_ASSERT_TRUE(c != EOF && size < sizeof(picture));
        if (!(art.unsynchronised && previous == 0xFF && c == 0)) {
            picture[size++] = (uint8_t)c;
        }
        previous = c;
    }
    fclose(file);
    TEST_ASSERT_EQUAL_UINT(PICTURE_SIZE, size);
    TEST_ASSERT_EQUAL_MEMORY(s_front, picture, PICTURE_SIZE);
}

static void test_pictures_in_id3(void) {
    static const struct {
        int version; bool unsync, extended; unsigned flags;
    } kinds[] = {
        { 2, false, false, 0u }, { 2, true, false, 0u }, { 3, false, false, 0u }, { 3, true, false, 0u },
        { 3, false, true, 0u },  { 3, true, true, 0u },  { 4, false, false, 0u }, { 4, false, true, 1u },
        { 4, false, false, 2u }, { 4, false, true, 3u },
    };
    for (size_t k = 0u; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
        for (unsigned order = 0u; order < 6u; ++order) {
            Id3 tag = { .version = kinds[k].version, .unsync = kinds[k].unsync, .extended = kinds[k].extended };
            const unsigned flags = kinds[k].flags;
            put_text_frame(&tag, "TIT2", NULL, "Title");
            if (order == 1u) { /* the back cover comes first */
                put_picture_frame(&tag, 4u, 0u, flags, s_back, PICTURE_SIZE);
            } else if (order == 2u) {
                put_picture_frame(&tag, 1u, 0u, flags, s_back, PICTURE_SIZE);
            }
            /* No front cover in the last few, so that any other will do. */
            put_picture_frame(&tag, order < 4u ? 3u : 0u, order % 2u, flags, s_front, PICTURE_SIZE);
            if (order == 3u || order == 4u) {
                put_picture_frame(&tag, 4u, 0u, flags, s_back, PICTURE_SIZE);
            } else if (order == 5u) {
                put_picture_frame(&tag, 2u, 0u, flags, s_back, PICTURE_SIZE);
            }
            put_text_frame(&tag, "TCOM", NULL, "After the pictures");
            save_mp3(&tag);
            check_picture(kinds[k].unsync || (flags & 2u));
            TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
            TEST_ASSERT_EQUAL_STRING("Title", tags.title);
            TEST_ASSERT_EQUAL_STRING("After the pictures", tags.composer);
        }
    }
}

static void test_pictures_elsewhere(void) {
    write_tagged_flac(s_front, s_back, PICTURE_SIZE);
    check_picture(false);

    Bytes ilst = {0};
    put_tag(&ilst, "\xA9nam", NULL, 1u, "Title", 5u);
    put_tag(&ilst, "covr", NULL, 13u, s_front, PICTURE_SIZE);
    put_tag(&ilst, "\xA9" "ART", NULL, 1u, "Artist", 6u);
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC, .tags = &ilst });
    free(ilst.data);
    check_picture(false);
    TEST_ASSERT_TRUE(TrackTags_Read(FILE_NAME, &tags));
    TEST_ASSERT_EQUAL_STRING("Artist", tags.artist);

    for (int aiff = 0; aiff < 2; ++aiff) {
        Bytes chunks = {0}, id3 = {0};
        Id3 tag = { .version = 3 };
        put_picture_frame(&tag, 3u, 0u, 0u, s_front, PICTURE_SIZE);
        put_id3(&id3, &tag);
        put_text(&chunks, aiff ? "ID3 " : "id3 ");
        aiff ? put_be(&chunks, id3.size, 4u) : put_le(&chunks, id3.size, 4u);
        put_be(&id3, 0u, id3.size % 2u);
        put(&chunks, id3.data, id3.size);
        write_pcm(aiff, &chunks);
        free(id3.data);
        free(chunks.data);
        check_picture(false);
    }
}

static void test_no_picture(void) {
    TrackArtwork art;
    Id3 tag = { .version = 3 };
    put_text_frame(&tag, "TIT2", NULL, "Title");
    save_mp3(&tag);
    TEST_ASSERT_FALSE(TrackTags_FindArtwork(FILE_NAME, &art));
    TEST_ASSERT_EQUAL_UINT32(0u, art.size);
    write_tagged_flac(NULL, NULL, 0u);
    TEST_ASSERT_FALSE(TrackTags_FindArtwork(FILE_NAME, &art));
    write_m4a_file(FILE_NAME, &(M4aOptions){ .content = M4A_AAC });
    TEST_ASSERT_FALSE(TrackTags_FindArtwork(FILE_NAME, &art));
    TEST_ASSERT_FALSE(TrackTags_FindArtwork("nuno_test_nothing", &art));
}

int main(void) {
    make_picture(s_front, PICTURE_SIZE, 1u);
    make_picture(s_back, PICTURE_SIZE, 100u);
    UNITY_BEGIN();
    RUN_TEST(test_genre_and_composer);
    RUN_TEST(test_loudness_in_id3);
    RUN_TEST(test_nonsense_for_loudness);
    RUN_TEST(test_flac_comments);
    RUN_TEST(test_wav_and_aiff);
    RUN_TEST(test_m4a);
    RUN_TEST(test_pictures_in_id3);
    RUN_TEST(test_pictures_elsewhere);
    RUN_TEST(test_no_picture);
    return UNITY_END();
}
