/*
 * Every kind of file, cut off and altered in many places. Nothing is expected of
 * the result, except that it comes in reasonable time and that sanitizers find
 * nothing wrong. Arguments: how many times more to do, and a seed.
 */
#include "make_m4a.h"
#include "make_tags.h"
#include "nuno/format_decoder.h"
#include "nuno/track_tags.h"

#define FILE_NAME "nuno_test_damaged.tmp"

static unsigned s_rounds = 1u;
static uint32_t s_seed = 12345u, s_random;

void setUp(void) { s_random = s_seed; }
void tearDown(void) { remove(FILE_NAME); }

static uint32_t next_random(uint32_t below) {
    s_random = s_random * 1664525u + 1013904223u;
    return (uint32_t)(((uint64_t)s_random * below) >> 32);
}

static void write_bytes(const uint8_t *data, size_t size) {
    FILE *file = fopen(FILE_NAME, "wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_UINT(size, fwrite(data, 1u, size, file));
    fclose(file);
}

/* Everything that the player does with a file. */
static void use_file(void) {
    static TrackTags tags;
    static float audio[8u * 1024u];
    TrackArtwork art;
    (void)TrackTags_Read(FILE_NAME, &tags);
    TEST_ASSERT_TRUE(memchr(tags.genre, 0, TRACK_TEXT_SIZE) && memchr(tags.composer, 0, TRACK_TEXT_SIZE));
    (void)TrackTags_FindArtwork(FILE_NAME, &art);

    FormatDecoder *decoder = format_decoder_create();
    if (format_decoder_open(decoder, FILE_NAME)) {
        TEST_ASSERT_TRUE(format_decoder_get_channels(decoder) <= 8u);
        TEST_ASSERT_TRUE(format_decoder_get_sample_rate(decoder) >= 32000u);
        const size_t length = (size_t)format_decoder_get_length(decoder);
        for (int i = 0; i < 40 && format_decoder_read(decoder, audio, 1024u) > 0u; ++i) {
        }
        const size_t places[] = { length / 2u, length > 100u ? length - 100u : 0u, next_random(0x7FFFFFFFu) };
        for (size_t i = 0u; i < 3u; ++i) {
            format_decoder_seek(decoder, places[i]);
            (void)format_decoder_read(decoder, audio, 1024u);
            (void)format_decoder_read(decoder, audio, 1024u);
        }
    }
    format_decoder_destroy(decoder);
}

/* Damage the file that was just written. The first `head` bytes, where the
 * structure is, get most of it. */
static void damage(size_t head) {
    static uint8_t whole[400000], data[400000];
    FILE *file = fopen(FILE_NAME, "rb");
    TEST_ASSERT_NOT_NULL(file);
    const size_t size = fread(whole, 1u, sizeof(whole), file);
    fclose(file);
    TEST_ASSERT_TRUE(size > 0u && size < sizeof(whole));
    head = head < size ? head : size;
    use_file();

    for (unsigned i = 0u; i < 60u * s_rounds; ++i) {
        write_bytes(whole, i % 3u ? next_random((uint32_t)head) : next_random((uint32_t)size));
        use_file();
    }
    for (unsigned i = 0u; i < 240u * s_rounds; ++i) {
        memcpy(data, whole, size);
        const unsigned changes = 1u + next_random(i % 2u ? 2u : 12u);
        for (unsigned k = 0u; k < changes; ++k) {
            size_t at = next_random((uint32_t)(next_random(4u) ? head : size));
            static const uint8_t odd[] = { 0x00, 0xFF, 0x7F, 0x80, 0x01 };
            switch (next_random(4u)) {
                case 0u: data[at] = odd[next_random(5u)]; break;
                case 1u: data[at] = (uint8_t)next_random(256u); break;
                case 2u: data[at] ^= (uint8_t)(1u << next_random(8u)); break;
                default: /* a whole number, such as a size */
                    for (size_t b = 0u; b < 4u && at + b < size; ++b) {
                        data[at + b] = odd[next_random(5u)];
                    }
                    break;
            }
        }
        write_bytes(data, size);
        use_file();
    }
}

static void test_id3(void) {
    static uint8_t picture[3000];
    make_picture(picture, sizeof(picture), 7u);
    for (int version = 2; version <= 4; ++version) {
        for (int unsync = 0; unsync < 2; ++unsync) {
            Id3 tag = { .version = version, .unsync = unsync && version < 4, .extended = unsync && version > 2 };
            Bytes out = {0};
            put_text_frame(&tag, "TIT2", NULL, "Title");
            put_text_frame(&tag, "TCON", NULL, "(17)");
            put_text_frame(&tag, "TXXX", "replaygain_track_gain", "-7.25 dB");
            put_text_frame(&tag, "COMM", "iTunNORM", " 000003E8 000007D0 0 0 0 0 00004000 00006000 0 0");
            put_picture_frame(&tag, 4u, 1u, (version == 4 && unsync) ? 3u : 0u, picture, sizeof(picture));
            put_picture_frame(&tag, 3u, 0u, 0u, picture, sizeof(picture));
            put_id3(&out, &tag);
            put_silent_mp3(&out, 10u);
            save(FILE_NAME, &out);
            damage(400u);
        }
    }
}

static void test_mp3(void) {
    static const Mp3Options options[] = {
        { .frames = 60u, .padded = true, .borrow = true, .notes = "Info", .delay = 576u, .padding = 1000u },
        { .frames = 60u, .varying = true, .notes = "Xing", .delay = 576u, .padding = 1000u },
        { .frames = 60u, .varying = true, .notes = "VBRI" },
        { .frames = 60u, .padded = true, .slow = true },
    };
    for (size_t i = 0u; i < sizeof(options) / sizeof(options[0]); ++i) {
        write_mp3_file(FILE_NAME, &options[i]);
        damage(1500u);
    }
}

static void test_flac(void) {
    FLAC__StreamMetadata *blocks[3] = { FLAC__metadata_object_new(FLAC__METADATA_TYPE_VORBIS_COMMENT),
                                        FLAC__metadata_object_new(FLAC__METADATA_TYPE_PICTURE),
                                        FLAC__metadata_object_new(FLAC__METADATA_TYPE_SEEKTABLE) };
    FLAC__StreamMetadata_VorbisComment_Entry entry;
    FLAC__metadata_object_vorbiscomment_entry_from_name_value_pair(&entry, "REPLAYGAIN_TRACK_GAIN", "-3 dB");
    FLAC__metadata_object_vorbiscomment_append_comment(blocks[0], entry, false);
    FLAC__metadata_object_picture_set_data(blocks[1], (FLAC__byte *)"0123456789", 10u, true);
    FLAC__metadata_object_seektable_template_append_spaced_points(blocks[2], 5u, 9000u);
    write_flac_file(FILE_NAME, 96000u, 24u, 2u, 9000u, blocks, 3u);
    for (int i = 0; i < 3; ++i) {
        FLAC__metadata_object_delete(blocks[i]);
    }
    damage(350u);
}

static void test_wav_and_aiff(void) {
    Bytes out = {0};
    put_text(&out, "RIFF"); put_le(&out, 0u, 4u);
    put_text(&out, "WAVEds64"); put_le(&out, 28u, 4u); put_le(&out, 0u, 8u); put_le(&out, 8000u, 8u); put_le(&out, 0u, 8u); put_le(&out, 0u, 4u);
    put_text(&out, "fmt "); put_le(&out, 40u, 4u); put_le(&out, 0xFFFEu, 2u); put_le(&out, 2u, 2u);
    put_le(&out, 48000u, 4u); put_le(&out, 288000u, 4u); put_le(&out, 6u, 2u); put_le(&out, 24u, 2u);
    put_le(&out, 22u, 2u); put_le(&out, 24u, 2u); put_le(&out, 3u, 4u); put_le(&out, 1u, 8u); put_le(&out, 0u, 8u);
    put_text(&out, "LIST"); put_le(&out, 18u, 4u); put_text(&out, "INFOINAM"); put_le(&out, 5u, 4u); put(&out, "Name\0", 6u);
    put_text(&out, "data"); put_le(&out, 0xFFFFFFFFu, 4u);
    for (unsigned i = 0u; i < 2000u; ++i) {
        put_be(&out, (uint32_t)numbered(i, 0u), 4u);
    }
    save(FILE_NAME, &out);
    damage(150u);

    put_text(&out, "FORM"); put_be(&out, 0u, 4u); put_text(&out, "AIFCCOMM"); put_be(&out, 24u, 4u);
    put_be(&out, 2u, 2u); put_be(&out, 2000u, 4u); put_be(&out, 16u, 2u);
    put_be(&out, 16383u + 15u, 2u); put_be(&out, 44100u << 16, 4u); put_be(&out, 0u, 4u);
    put_text(&out, "sowt"); put_be(&out, 0u, 2u);
    put_text(&out, "NAME"); put_be(&out, 4u, 4u); put_text(&out, "Name");
    put_text(&out, "SSND"); put_be(&out, 8008u, 4u); put_be(&out, 0u, 8u);
    for (unsigned i = 0u; i < 2000u; ++i) {
        put_be(&out, (uint32_t)numbered(i, 0u), 4u);
    }
    save(FILE_NAME, &out);
    damage(100u);
}

static void test_m4a(void) {
    static uint8_t picture[500];
    make_picture(picture, sizeof(picture), 7u);
    for (int content = M4A_ALAC; content <= M4A_PLAIN; ++content) {
        for (int variation = 0; variation < 2; ++variation) {
            Bytes ilst = {0};
            put_tag(&ilst, "\xA9nam", NULL, 1u, "Title", 5u);
            put_tag(&ilst, "gnre", NULL, 0u, "\0\x12", 2u);
            put_tag(&ilst, "----", "replaygain_track_gain", 1u, "-2.00 dB", 8u);
            put_tag(&ilst, "covr", NULL, 13u, picture, sizeof(picture));
            write_m4a_file(FILE_NAME, &(M4aOptions){
                .content = (M4aContent)content, .rate = 48000u, .bits = 24u, .channels = 2u, .frames = 3000u,
                .packet_frames = 100u, .tags = &ilst, .edit_list = variation, .long_offsets = variation,
                .version_1 = variation, .quicktime = variation, .other_tracks = variation });
            free(ilst.data);
            damage(2500u);
        }
    }
}

int main(int argc, char **argv) {
    s_rounds = argc > 1 ? (unsigned)atoi(argv[1]) : 1u;
    s_seed = argc > 2 ? (uint32_t)atoi(argv[2]) : s_seed;
    UNITY_BEGIN();
    RUN_TEST(test_id3);
    RUN_TEST(test_mp3);
    RUN_TEST(test_flac);
    RUN_TEST(test_wav_and_aiff);
    RUN_TEST(test_m4a);
    return UNITY_END();
}
