#include "flac_writer.h"

#include "FLAC/metadata.h"

#include <stdio.h>
#include <string.h>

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
        FLAC__stream_encoder_init_stream(e, write_cb, seek_cb, tell_cb, NULL, writer) == FLAC__STREAM_ENCODER_INIT_STATUS_OK) {
        return true;
    }
    writer->failed = true;
    (void)FlacWriter_Close(writer);
    return false;
}

bool FlacWriter_Add(FlacWriter *writer, const uint8_t *pcm, uint32_t samples) {
    static FLAC__int32 wide[2u * ADD_SAMPLES];
    while (samples > 0u && !writer->failed) {
        uint32_t count = samples < ADD_SAMPLES ? samples : ADD_SAMPLES;
        for (uint32_t i = 0; i < 2u * count; i++, pcm += 2) {
            wide[i] = (int16_t)(pcm[0] | pcm[1] << 8);
        }
        writer->failed = !FLAC__stream_encoder_process_interleaved(writer->encoder, wide, count);
        samples -= count;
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

/* Returns the value's offset, or zero if it isn't there. With match set,
 * require the existing value too. */
static uint64_t find_tag(const DockFiles *files, DockFile *file, const char *name, const char *value, bool match) {
    uint8_t head[4];
    char text[64];
    size_t got, name_size = strlen(name), value_size = strlen(value);
    uint64_t at = 4u, found = 0u;
    bool last = false;
    while (!found && !last && files->seek(file, at) && files->read(file, head, 4u, &got) && got == 4u) {
        uint32_t size = (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 | head[3];
        last = (head[0] & 0x80u) != 0u;
        uint64_t block = at + 4u;
        at = block + size;
        if ((head[0] & 0x7Fu) != FLAC__METADATA_TYPE_VORBIS_COMMENT) {
            continue;
        }
        if (!files->read(file, head, 4u, &got) || got != 4u) {
            break;
        }
        uint64_t entry = block + 4u + le32(head) + 4u;
        while (entry + 4u <= at && files->seek(file, entry) && files->read(file, head, 4u, &got) && got == 4u) {
            uint32_t length = le32(head);
            if (length > at - entry - 4u) {
                return 0u; /* a broken comment must not reach into the audio */
            }
            size_t want = length < sizeof(text) ? length : sizeof(text);
            if (!files->read(file, text, want, &got) || got != want) {
                break;
            }
            if (length == name_size + 1u + value_size && length <= sizeof(text) &&
                memcmp(text, name, name_size) == 0 && text[name_size] == '=' &&
                (!match || memcmp(text + name_size + 1u, value, value_size) == 0)) {
                found = entry + 4u + name_size + 1u;
                break;
            }
            entry += 4u + length;
        }
    }
    return found;
}

bool FlacWriter_IsTrack(const DockFiles *files, const char *path, const char *disc, unsigned number) {
    DockFile *file = files->open(files->context, path, false);
    if (!file) {
        return false;
    }
    char magic[4], track[12];
    size_t got;
    snprintf(track, sizeof(track), "%u", number);
    bool ok = files->read(file, magic, 4u, &got) && got == 4u && memcmp(magic, "fLaC", 4u) == 0 &&
              find_tag(files, file, "MUSICBRAINZ_DISCID", disc, true) && find_tag(files, file, "TRACKNUMBER", track, true);
    return files->close(file) && ok;
}

bool FlacWriter_PatchTag(const DockFiles *files, const char *path, const char *name, const char *value) {
    DockFile *file = files->edit(files->context, path);
    if (!file) {
        return false;
    }
    uint64_t found = find_tag(files, file, name, value, false);
    bool ok = found && files->seek(file, found) && files->write(file, value, strlen(value));
    return files->close(file) && ok;
}
