#include "flac_writer.h"

#include "FLAC/metadata.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PADDING_BYTES 8192u /* room to correct names later without rewriting the file */
#define SEEK_SAMPLES  (10u * 44100u)
#define ADD_SAMPLES   588u

static bool flush(FlacWriter *writer) {
    if (writer->held > 0u && !writer->failed) {
        writer->failed = !writer->files->write(writer->file, writer->buffer, writer->held);
    }
    writer->position += writer->held;
    writer->held = writer->cursor = 0u;
    return !writer->failed;
}

static FLAC__StreamEncoderWriteStatus write_cb(const FLAC__StreamEncoder *encoder, const FLAC__byte data[], size_t size,
                                               uint32_t samples, uint32_t frame, void *context) {
    (void)encoder, (void)samples, (void)frame;
    FlacWriter *writer = context;
    while (size > 0u) {
        if (writer->cursor == FLAC_WRITER_BUFFER && !flush(writer)) {
            return FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
        }
        size_t part = FLAC_WRITER_BUFFER - writer->cursor;
        part = part < size ? part : size;
        memcpy(writer->buffer + writer->cursor, data, part);
        writer->cursor += (uint32_t)part;
        writer->held = writer->cursor > writer->held ? writer->cursor : writer->held;
        data += part;
        size -= part;
    }
    return FLAC__STREAM_ENCODER_WRITE_STATUS_OK;
}

static FLAC__StreamEncoderSeekStatus seek_cb(const FLAC__StreamEncoder *encoder, FLAC__uint64 to, void *context) {
    (void)encoder;
    FlacWriter *writer = context;
    if (!flush(writer) || !writer->files->seek(writer->file, to)) {
        writer->failed = true;
        return FLAC__STREAM_ENCODER_SEEK_STATUS_ERROR;
    }
    writer->position = to;
    return FLAC__STREAM_ENCODER_SEEK_STATUS_OK;
}

static FLAC__StreamEncoderTellStatus tell_cb(const FLAC__StreamEncoder *encoder, FLAC__uint64 *at, void *context) {
    (void)encoder;
    const FlacWriter *writer = context;
    *at = writer->position + writer->cursor;
    return FLAC__STREAM_ENCODER_TELL_STATUS_OK;
}

static bool add_metadata(FlacWriter *writer, uint64_t samples, const char *const *tags) {
    FLAC__StreamMetadata *comment = writer->metadata[0] = FLAC__metadata_object_new(FLAC__METADATA_TYPE_VORBIS_COMMENT);
    FLAC__StreamMetadata *seek = writer->metadata[1] = FLAC__metadata_object_new(FLAC__METADATA_TYPE_SEEKTABLE);
    FLAC__StreamMetadata *padding = writer->metadata[2] = FLAC__metadata_object_new(FLAC__METADATA_TYPE_PADDING);
    if (!comment || !seek || !padding) {
        return false;
    }
    for (; *tags; tags++) {
        FLAC__StreamMetadata_VorbisComment_Entry entry = { (FLAC__uint32)strlen(*tags), (FLAC__byte *)*tags };
        if (!FLAC__metadata_object_vorbiscomment_append_comment(comment, entry, true)) {
            return false;
        }
    }
    padding->length = PADDING_BYTES;
    return FLAC__metadata_object_seektable_template_append_spaced_points_by_samples(seek, SEEK_SAMPLES, samples) &&
           FLAC__metadata_object_seektable_template_sort(seek, true) &&
           FLAC__stream_encoder_set_metadata(writer->encoder, writer->metadata, 3u);
}

bool FlacWriter_Open(FlacWriter *writer, const DockFiles *files, const char *path,
                     uint64_t samples, const char *const *tags) {
    memset(writer, 0, offsetof(FlacWriter, buffer));
    writer->files = files;
    writer->file = files->open(files->context, path, true);
    writer->encoder = FLAC__stream_encoder_new();
    FLAC__StreamEncoder *e = writer->encoder;
    /* No linear prediction: libFLAC does that in double precision, which this
     * processor lacks. The files come out a few percent larger. */
    if (writer->file && e &&
        FLAC__stream_encoder_set_channels(e, 2u) && FLAC__stream_encoder_set_bits_per_sample(e, 16u) &&
        FLAC__stream_encoder_set_sample_rate(e, 44100u) && FLAC__stream_encoder_set_compression_level(e, 2u) &&
        FLAC__stream_encoder_set_blocksize(e, 4096u) && FLAC__stream_encoder_set_max_residual_partition_order(e, 5u) &&
        FLAC__stream_encoder_set_total_samples_estimate(e, samples) && add_metadata(writer, samples, tags) &&
        FLAC__stream_encoder_init_stream(e, write_cb, seek_cb, tell_cb, NULL, writer) == FLAC__STREAM_ENCODER_INIT_STATUS_OK &&
        files->sync(writer->file)) {
        return true;
    }
    writer->failed = true;
    (void)FlacWriter_Close(writer);
    return false;
}

bool FlacWriter_Add(FlacWriter *writer, const uint8_t *pcm, uint32_t samples) {
    static FLAC__int32 wide[2u * ADD_SAMPLES];
    uint64_t before = writer->position;
    while (samples > 0u && !writer->failed) {
        uint32_t count = samples < ADD_SAMPLES ? samples : ADD_SAMPLES;
        for (uint32_t i = 0; i < 2u * count; i++, pcm += 2) {
            wide[i] = (int16_t)(pcm[0] | pcm[1] << 8);
        }
        writer->failed = !FLAC__stream_encoder_process_interleaved(writer->encoder, wide, count);
        samples -= count;
    }
    /* A subsequent CD read can disconnect the card without warning. Every cluster
     * written so far must be reachable from the unfinished song after remount. */
    if (!writer->failed && writer->position != before) {
        writer->failed = !writer->files->sync(writer->file);
    }
    return !writer->failed;
}

bool FlacWriter_Close(FlacWriter *writer) {
    bool ok = !writer->failed;
    if (writer->encoder) {
        ok = FLAC__stream_encoder_finish(writer->encoder) && ok;
        FLAC__stream_encoder_delete(writer->encoder);
        writer->encoder = NULL;
    }
    for (unsigned i = 0; i < 3u; i++) {
        if (writer->metadata[i]) {
            FLAC__metadata_object_delete(writer->metadata[i]);
            writer->metadata[i] = NULL;
        }
    }
    if (writer->file) {
        ok = flush(writer) && ok;
        ok = writer->files->close(writer->file) && ok;
        writer->file = NULL;
    }
    return ok && !writer->failed;
}

static uint32_t le32(const uint8_t *p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

#define TAG_ROOM 64u /* all that we look for is shorter */

static bool read_exact(const DockFiles *files, DockFile *file, void *data, size_t size) {
    size_t got;
    return files->read(file, data, size, &got) && got == size;
}

/* A zero offset means no such tag. False means the card could not be read. */
static bool find_tag(const DockFiles *files, DockFile *file, const char *name, char value[TAG_ROOM], uint64_t *offset) {
    uint8_t head[4];
    char text[TAG_ROOM];
    size_t name_size = strlen(name);
    uint64_t at = 4u, end = files->size(file);
    bool last = false;
    *offset = 0u;
    if (end < at) return false; /* a verified FLAC already yielded four bytes */
    while (!last && at + 4u <= end) {
        if (!files->seek(file, at) || !read_exact(files, file, head, 4u)) return false;
        uint32_t size = (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 | head[3];
        last = (head[0] & 0x80u) != 0u;
        uint64_t block = at + 4u;
        at = block + size;
        if (at > end) break; /* truncated metadata */
        if ((head[0] & 0x7Fu) != FLAC__METADATA_TYPE_VORBIS_COMMENT) {
            continue;
        }
        if (size < 8u) break;
        if (!read_exact(files, file, head, 4u)) return false;
        uint64_t entry = block + 4u + le32(head) + 4u;
        while (entry + 4u <= at) {
            if (!files->seek(file, entry) || !read_exact(files, file, head, 4u)) return false;
            uint32_t length = le32(head);
            if (length > at - entry - 4u) {
                return true; /* a broken comment must not reach into the audio */
            }
            size_t want = length < sizeof(text) ? length : sizeof(text);
            if (!read_exact(files, file, text, want)) return false;
            /* Names count in upper and lower case alike, and other programs change them. */
            if (length > name_size && length <= sizeof(text) && text[name_size] == '=' && strncasecmp(text, name, name_size) == 0) {
                memcpy(value, text + name_size + 1u, length - name_size - 1u);
                value[length - name_size - 1u] = '\0';
                *offset = entry + 4u + name_size + 1u;
                return true;
            }
            entry += 4u + length;
        }
    }
    return true;
}

/* "2", "02" and "2/12" are all the second one. */
static bool same_number(const char *text, unsigned number) {
    char *end;
    text += strspn(text, " ");
    unsigned long value = strtoul(text, &end, 10);
    end += strspn(end, " ");
    return *text >= '0' && *text <= '9' && value == number && (*end == '\0' || *end == '/');
}

static TrackMatch check_track(const DockFiles *files, DockFile *file, const char *disc, unsigned number) {
    char magic[4], value[TAG_ROOM];
    size_t got;
    uint64_t offset;
    if (!files->read(file, magic, 4u, &got)) return TRACK_ERROR;
    if (got != 4u) return files->size(file) >= 4u ? TRACK_ERROR : TRACK_OTHER;
    if (memcmp(magic, "fLaC", 4u) != 0) return TRACK_OTHER;
    if (!find_tag(files, file, "MUSICBRAINZ_DISCID", value, &offset)) return TRACK_ERROR;
    if (!offset || strcmp(value, disc) != 0) return TRACK_OTHER;
    if (!find_tag(files, file, "TRACKNUMBER", value, &offset)) return TRACK_ERROR;
    return offset && same_number(value, number) ? TRACK_MATCH : TRACK_OTHER;
}

TrackMatch FlacWriter_CheckTrack(const DockFiles *files, const char *path, const char *disc, unsigned number) {
    DockFile *file = files->open(files->context, path, false);
    if (!file) {
        return files->look(files->context, path) == FILE_MISSING ? TRACK_OTHER : TRACK_ERROR;
    }
    TrackMatch match = check_track(files, file, disc, number);
    return files->close(file) ? match : TRACK_ERROR;
}

TrackMatch FlacWriter_AudioSum(const DockFiles *files, const char *path, char sum[AUDIO_SUM_ROOM]) {
    uint8_t head[8u + FLAC__STREAM_METADATA_STREAMINFO_LENGTH];
    size_t got = 0;
    DockFile *file = files->open(files->context, path, false);
    if (!file) {
        return files->look(files->context, path) == FILE_MISSING ? TRACK_OTHER : TRACK_ERROR;
    }
    bool ok = files->read(file, head, sizeof(head), &got);
    if (!files->close(file) || !ok) return TRACK_ERROR;
    if (got != sizeof(head) || memcmp(head, "fLaC", 4u) != 0 || (head[4] & 0x7Fu) != FLAC__METADATA_TYPE_STREAMINFO) {
        return TRACK_OTHER;
    }
    const uint8_t *md5 = head + sizeof(head) - 16u; /* the last thing in that block */
    for (unsigned i = 0; i < 16u; i++) {
        snprintf(sum + 2u * i, 3u, "%02x", md5[i]);
    }
    return TRACK_MATCH;
}

bool FlacWriter_PatchTag(const DockFiles *files, const char *path, const char *name, const char *value) {
    char before[TAG_ROOM];
    DockFile *file = files->edit(files->context, path);
    if (!file) {
        return false;
    }
    uint64_t found;
    bool ok = find_tag(files, file, name, before, &found) && found && strlen(before) == strlen(value) &&
              files->seek(file, found) && files->write(file, value, strlen(value));
    return files->close(file) && ok;
}
