#include "flac_writer.h"

#include "checksum.h"
#include "usb_drives.h"
#include "FLAC/metadata.h"
#include "private/crc.h"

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
     * written so far must be reachable from the temporary file after remount. */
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

/* PatchTag edits the first match that fits in its buffer. Any later
 * occurrences are fixed metadata, even when their spelling differs. */
typedef struct {
    uint64_t end; /* offset just past the comment block */
    bool gain, peak;
} AlbumFields;

static MetadataResult crc_field(const DockFiles *files, DockFile *file, uint32_t *left, AlbumFields *seen, FlacMetadataCrc *crc) {
    uint8_t length[4];
    if (*left < 4u) return METADATA_STRANGE;
    if (!read_exact(files, file, length, 4u)) return METADATA_FAILED;
    uint32_t size = le32(length);
    if (size > *left - 4u) return METADATA_STRANGE;
    *left -= 4u + size;
    crc->fixed = Crc32(crc->fixed, length, 4u);
    uint32_t *value = &crc->fixed;
    for (uint32_t at = 0; at < size;) {
        char part[128];
        size_t n = size - at < sizeof(part) ? size - at : sizeof(part);
        if (!read_exact(files, file, part, n)) return METADATA_FAILED;
        const size_t key = sizeof("REPLAYGAIN_ALBUM_GAIN=") - 1u;
        size_t skip = 0;
        if (seen && !at && size <= TAG_ROOM && n >= key) {
            if (!seen->gain && !strncasecmp(part, "REPLAYGAIN_ALBUM_GAIN=", key)) {
                seen->gain = true;
                value = &crc->gain;
            } else if (!seen->peak && !strncasecmp(part, "REPLAYGAIN_ALBUM_PEAK=", key)) {
                seen->peak = true;
                value = &crc->peak;
            }
            if (value != &crc->fixed) {
                crc->fixed = Crc32(crc->fixed, part, key);
                skip = key;
                /* A song we keep in place can have its tags anywhere. */
                size_t width = value == &crc->gain ? 9u : 8u;
                uint64_t offset = seen->end - *left - size + key;
                unsigned first = CARD_SECTOR - offset % CARD_SECTOR;
                if (size == key + width && first < width) {
                    FlacTagSplit *split = value == &crc->gain ? &crc->gain_split : &crc->peak_split;
                    split->first = first;
                    split->head = Crc32(0, part + key, first);
                    split->tail = Crc32(0, part + key + first, width - first);
                }
            }
        }
        *value = Crc32(*value, part + skip, n - skip);
        at += n;
    }
    return METADATA_KNOWN;
}

/* Every size is checked before anything is read, so a read only fails if the card does. */
static MetadataResult metadata_crc(const DockFiles *files, DockFile *file, FlacMetadataCrc *crc) {
    uint8_t head[4], length[8];
    uint64_t end = files->size(file);
    if (end < 4u) return METADATA_STRANGE;
    if (!read_exact(files, file, head, 4u)) return METADATA_FAILED;
    if (memcmp(head, "fLaC", 4u)) return METADATA_STRANGE;
    for (unsigned i = 0; i < 8u; i++) length[i] = (uint8_t)(end >> (8u * i));
    crc->fixed = Crc32(0, length, sizeof(length));
    bool comments = false;
    for (uint64_t at = 4u; at + 4u <= end;) {
        if (!read_exact(files, file, head, 4u)) return METADATA_FAILED;
        bool last = (head[0] & 0x80u) != 0u;
        uint8_t type = head[0] & 0x7Fu;
        uint32_t bytes = (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 | head[3];
        uint64_t next = at + 4u + bytes;
        if (next >= end || type == 127u) return METADATA_STRANGE;
        if (at == 4u) {
            uint8_t info[FLAC__STREAM_METADATA_STREAMINFO_LENGTH];
            if (type != FLAC__METADATA_TYPE_STREAMINFO || bytes != sizeof(info)) return METADATA_STRANGE;
            if (!read_exact(files, file, info, bytes)) return METADATA_FAILED;
            crc->fixed = Crc32(crc->fixed, info, bytes);
        } else if (type == FLAC__METADATA_TYPE_VORBIS_COMMENT) {
            uint8_t count[4];
            if (comments) return METADATA_STRANGE;
            comments = true;
            MetadataResult result = crc_field(files, file, &bytes, NULL, crc);
            if (result != METADATA_KNOWN) return result;
            if (bytes < 4u) return METADATA_STRANGE;
            if (!read_exact(files, file, count, 4u)) return METADATA_FAILED;
            bytes -= 4u;
            crc->fixed = Crc32(crc->fixed, count, 4u);
            AlbumFields seen = { .end = next };
            for (uint32_t n = le32(count); n; n--) {
                result = crc_field(files, file, &bytes, &seen, crc);
                if (result != METADATA_KNOWN) return result;
            }
            if (bytes) return METADATA_STRANGE;
        } else if (type == FLAC__METADATA_TYPE_STREAMINFO) {
            return METADATA_STRANGE;
        } else if (!last && !files->seek(file, next)) {
            return METADATA_FAILED;
        }
        if (last) return METADATA_KNOWN;
        at = next;
    }
    return METADATA_STRANGE;
}

MetadataResult FlacWriter_MetadataCrc(const DockFiles *files, const char *path, FlacMetadataCrc *crc) {
    DockFile *file = files->open(files->context, path, false);
    if (!file) return METADATA_FAILED;
    FlacMetadataCrc sum = {0};
    MetadataResult result = metadata_crc(files, file, &sum);
    if (!files->close(file)) return METADATA_FAILED;
    if (result == METADATA_KNOWN) *crc = sum;
    return result;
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
        return files->identify(files->context, path, NULL) == FILE_MISSING ? TRACK_OTHER : TRACK_ERROR;
    }
    TrackMatch match = check_track(files, file, disc, number);
    return files->close(file) ? match : TRACK_ERROR;
}

bool FlacWriter_DiscOf(const DockFiles *files, const char *path, char *disc, size_t room) {
    char magic[4], value[TAG_ROOM];
    size_t got = 0;
    uint64_t offset = 0;
    disc[0] = '\0';
    DockFile *file = files->open(files->context, path, false);
    if (!file) {
        return false;
    }
    bool ok = files->read(file, magic, 4u, &got);
    if (ok && got == 4u && memcmp(magic, "fLaC", 4u) == 0) {
        ok = find_tag(files, file, "MUSICBRAINZ_DISCID", value, &offset);
    }
    if (ok && offset && strlen(value) < room) {
        strcpy(disc, value);
    }
    return files->close(file) && ok;
}

bool FlacWriter_IsTrack(const DockFiles *files, const char *path, const char *disc, unsigned number) {
    return FlacWriter_CheckTrack(files, path, disc, number) == TRACK_MATCH;
}

static bool copy_bytes(FlacWriter *writer, DockFile *in, uint64_t bytes) {
    const DockFiles *files = writer->files;
    while (bytes) {
        size_t n = bytes < sizeof(writer->buffer) ? (size_t)bytes : sizeof(writer->buffer);
        if (!read_exact(files, in, writer->buffer, n) || !files->write(writer->file, writer->buffer, n)) {
            return false;
        }
        bytes -= n;
    }
    return true;
}

static bool write_le32(const DockFiles *files, DockFile *file, uint32_t n) {
    const uint8_t bytes[] = { (uint8_t)n, (uint8_t)(n >> 8), (uint8_t)(n >> 16), (uint8_t)(n >> 24) };
    return files->write(file, bytes, sizeof(bytes));
}

static bool naming_field(const char *prefix, size_t size) {
    static const char *const keys[] = {
        "TITLE=", "ARTIST=", "ALBUM=", "ALBUMARTIST=", "DISCNUMBER=", "DISCTOTAL=", "DATE=", "GENRE=",
        "REPLAYGAIN_ALBUM_GAIN=", "REPLAYGAIN_ALBUM_PEAK="
    };
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        size_t n = strlen(keys[i]);
        if (size >= n && strncasecmp(prefix, keys[i], n) == 0) return true;
    }
    return false;
}

/* A bad comment length can put the end of the block in the middle of the
 * music. Follow the rest of the metadata and require the first frame there,
 * with its sync code, frame or sample number zero and a valid header CRC. */
static bool first_frame_after(const DockFiles *files, DockFile *in, uint64_t at, uint64_t size, bool last) {
    uint8_t head[10]; /* through the CRC even with explicit block size and rate */
    while (!last) {
        if (size - at < 4u || !files->seek(in, at) || !read_exact(files, in, head, 4u)) return false;
        uint8_t type = head[0] & 0x7Fu;
        if (type == FLAC__METADATA_TYPE_STREAMINFO || type == 127u) return false;
        last = (head[0] & 0x80u) != 0u;
        at += 4u + ((uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 | head[3]);
        if (at > size) return false;
    }
    if (size - at < sizeof(head) || !files->seek(in, at) || !read_exact(files, in, head, sizeof(head))) return false;
    unsigned block = head[2] >> 4, rate = head[2] & 15u;
    if (head[0] != 0xFFu || (head[1] & 0xFEu) != 0xF8u || !block || rate == 15u ||
        (head[3] >> 4) > 10u || (head[3] & 1u) || head[4] != 0u) return false;
    unsigned n = 5u + (block == 6u ? 1u : block == 7u ? 2u : 0u) + (rate == 12u ? 1u : rate > 12u ? 2u : 0u);
    return FLAC__crc8(head, n) == head[n];
}

/* A forced copy can adopt a different album name. If one old song has to
 * come along, replace the naming and album gain fields in its Vorbis comment. Copy
 * pictures, seek points, audio frames and unrelated tags byte for byte. */
static bool copy_named(FlacWriter *writer, DockFile *in, const char *const *names) {
    const DockFiles *files = writer->files;
    DockFile *out = writer->file;
    uint64_t size = files->size(in), at = 4u;
    uint8_t head[4], length[4];
    if (!read_exact(files, in, head, 4u) || memcmp(head, "fLaC", 4u) || !files->write(out, head, 4u)) return false;
    while (at + 4u <= size && read_exact(files, in, head, 4u)) {
        uint32_t bytes = (uint32_t)head[1] << 16 | (uint32_t)head[2] << 8 | head[3];
        uint64_t block = at + 4u;
        at = block + bytes;
        if (at > size) return false;
        if ((head[0] & 0x7Fu) != FLAC__METADATA_TYPE_VORBIS_COMMENT) {
            if ((head[0] & 0x80u) || !files->write(out, head, 4u) || !copy_bytes(writer, in, bytes)) return false;
            continue;
        }
        if (bytes < 8u || !read_exact(files, in, length, 4u)) return false;
        uint32_t vendor = le32(length);
        if (vendor > bytes - 8u) return false;
        uint64_t pos = block + 8u + vendor;
        /* An editor can put other blocks before the comments, or use a long
         * vendor string. Keep the first two fields (album gain and peak) in
         * one sector. Only the output block moves past the padding. */
        size_t room = CARD_SECTOR - pos % CARD_SECTOR;
        if (names[0] && names[1] && room < 8u + strlen(names[0]) + strlen(names[1])) {
            size_t pad = room < 4u ? 4u : room;
            memset(writer->buffer, 0, pad);
            writer->buffer[0] = FLAC__METADATA_TYPE_PADDING;
            writer->buffer[2] = (uint8_t)((pad - 4u) >> 8);
            writer->buffer[3] = (uint8_t)(pad - 4u);
            if (!files->write(out, writer->buffer, pad)) return false;
            block += pad;
        }
        if (!files->write(out, head, 4u) || !files->write(out, length, 4u) || !copy_bytes(writer, in, vendor) ||
            !read_exact(files, in, length, 4u) || !files->write(out, length, 4u)) return false;
        uint32_t old = le32(length), count = 0u;
        for (; *names; names++, count++) {
            size_t n = strlen(*names);
            if (!write_le32(files, out, (uint32_t)n) || !files->write(out, *names, n)) return false;
        }
        /* Like find_tag, look past a short count. Even the disc ID can be
         * there. Keep complete fields before any spare bytes at the end. */
        for (uint32_t i = 0; i < old || pos + 4u <= at; i++) {
            if (pos + 4u > at || !read_exact(files, in, length, 4u)) return false;
            uint32_t n = le32(length);
            if (i >= old && (!n || n > at - pos - 4u)) break;
            pos += 4u + (uint64_t)n;
            char prefix[24];
            size_t want = n < sizeof(prefix) ? n : sizeof(prefix);
            if (pos > at || !read_exact(files, in, prefix, want)) return false;
            if (naming_field(prefix, want)) {
                if (!files->seek(in, pos)) return false;
            } else {
                if (!files->write(out, length, 4u) || !files->write(out, prefix, want) ||
                    !copy_bytes(writer, in, n - want)) return false;
                count++;
            }
        }
        /* The block length is big-endian, the comment count little-endian. */
        uint64_t new_size = files->size(out) - block;
        if (new_size > 0xFFFFFFu || !first_frame_after(files, in, at, size, (head[0] & 0x80u) != 0u) ||
            !files->seek(in, at) || !copy_bytes(writer, in, size - at)) return false;
        head[1] = (uint8_t)(new_size >> 16);
        head[2] = (uint8_t)(new_size >> 8);
        head[3] = (uint8_t)new_size;
        return files->seek(out, block - 4u) && files->write(out, head, 4u) &&
               files->seek(out, block + 4u + vendor) && write_le32(files, out, count);
    }
    return false;
}

bool FlacWriter_CopyNamed(FlacWriter *writer, const DockFiles *files, const char *from, const char *to,
                          const char *const *names) {
    DockFile *in = files->open(files->context, from, false);
    if (!in) return false;
    writer->files = files;
    writer->file = files->open(files->context, to, true);
    bool ok = writer->file && copy_named(writer, in, names);
    if (writer->file) ok = files->close(writer->file) && ok;
    writer->file = NULL;
    return files->close(in) && ok;
}

TagResult FlacWriter_PatchTag(const DockFiles *files, const char *path, const char *name, const char *value) {
    char before[TAG_ROOM];
    DockFile *file = files->edit(files->context, path);
    if (!file) {
        return TAG_FAILED;
    }
    uint64_t found;
    bool ok = find_tag(files, file, name, before, &found);
    bool fits = ok && found && strlen(before) == strlen(value);
    if (fits && strcmp(before, value) != 0) ok = files->seek(file, found) && files->write(file, value, strlen(value));
    ok = files->close(file) && ok;
    return !ok ? TAG_FAILED : fits ? TAG_CHANGED : TAG_ABSENT;
}
