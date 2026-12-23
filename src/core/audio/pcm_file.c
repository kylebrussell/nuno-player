#include "core/audio/pcm_file.h"

#include <string.h>

#define MAX_CHUNKS 1000 /* a damaged file must not keep us busy for ever */

static bool read_at(FILE *file, long offset, void *data, size_t size) {
    return offset >= 0 && fseek(file, offset, SEEK_SET) == 0 && fread(data, 1u, size, file) == size;
}

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static uint32_t le32(const uint8_t *p) {
    return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static uint32_t be16(const uint8_t *p) {
    return ((uint32_t)p[0] << 8) | p[1];
}

static uint32_t le16(const uint8_t *p) {
    return ((uint32_t)p[1] << 8) | p[0];
}

static bool is(const uint8_t *id, const char *name) {
    return memcmp(id, name, 4u) == 0;
}

bool PcmFile_Recognise(const uint8_t *header, bool *aiff) {
    *aiff = is(header, "FORM") && (is(header + 8, "AIFF") || is(header + 8, "AIFC"));
    /* RF64 and BW64 are for more than 4 GB, but turn up on small files too. */
    return *aiff || ((is(header, "RIFF") || is(header, "RF64") || is(header, "BW64")) &&
                     is(header + 8, "WAVE"));
}

static bool read_wav_format(FILE *file, long at, uint32_t size, PcmFile *pcm) {
    uint8_t fmt[40] = {0};
    size_t wanted = size < sizeof(fmt) ? size : sizeof(fmt);
    if (wanted < 16u || !read_at(file, at, fmt, wanted)) {
        return false;
    }
    uint32_t tag = le16(fmt), align = le16(fmt + 12), bits = le16(fmt + 14);
    if (tag == 0xFFFEu && wanted >= 26u) {
        tag = le16(fmt + 24); /* extensible: the start of a GUID */
    }
    pcm->channels = le16(fmt + 2);
    pcm->rate = le32(fmt + 4);
    if (pcm->channels == 0u || (tag != 1u && tag != 3u)) {
        return false;
    }
    /* 20 bits, say, come in the top of 3 or 4 bytes. */
    pcm->sample_bytes = (align % pcm->channels == 0u && align > 0u) ? align / pcm->channels
                                                                   : (bits + 7u) / 8u;
    pcm->format = (tag == 3u) ? PCM_FLOAT : (pcm->sample_bytes == 1u) ? PCM_UNSIGNED : PCM_LITTLE;
    return true;
}

/* COMM. The rate is an 80-bit floating-point number. */
static bool read_aiff_format(FILE *file, long at, uint32_t size, bool compressed, PcmFile *pcm) {
    uint8_t comm[22] = {0};
    size_t wanted = compressed ? 22u : 18u;
    if (size < wanted || !read_at(file, at, comm, wanted)) {
        return false;
    }
    int exponent = (int)(be16(comm + 8) & 0x7FFFu) - 16383;
    uint32_t mantissa = be32(comm + 10); /* the top half; a 1, then the fraction */
    if (exponent < 0 || exponent > 30) {
        return false;
    }
    pcm->rate = mantissa >> (31 - exponent);
    pcm->channels = be16(comm);
    pcm->frames = be32(comm + 2);
    pcm->sample_bytes = (be16(comm + 6) + 7u) / 8u;
    pcm->format = PCM_BIG;
    if (!compressed) {
        return true;
    }

    static const struct { char type[5]; uint8_t bytes, format; } types[] = {
        { "NONE", 0, PCM_BIG }, { "twos", 0, PCM_BIG }, { "sowt", 0, PCM_LITTLE },
        { "in24", 3, PCM_BIG }, { "in32", 4, PCM_BIG }, { "42ni", 3, PCM_LITTLE },
        { "23ni", 4, PCM_LITTLE }, { "raw ", 1, PCM_UNSIGNED },
        { "fl32", 4, PCM_BIG | PCM_FLOAT }, { "FL32", 4, PCM_BIG | PCM_FLOAT },
    };
    for (size_t i = 0u; i < sizeof(types) / sizeof(types[0]); ++i) {
        if (is(comm + 18, types[i].type)) {
            pcm->format = types[i].format;
            pcm->sample_bytes = types[i].bytes ? types[i].bytes : pcm->sample_bytes;
            return true;
        }
    }
    return false;
}

bool PcmFile_Read(FILE *file, long start, long file_size, PcmFile *pcm) {
    memset(pcm, 0, sizeof(*pcm));
    uint8_t header[12];
    bool aiff = false, known = false;
    if (!read_at(file, start, header, 12u) || !PcmFile_Recognise(header, &aiff)) {
        return false;
    }
    const bool compressed = aiff && header[11] == 'C';
    uint64_t data_size = 0u, long_size = 0u;
    long at = start + 12;

    for (int i = 0; i < MAX_CHUNKS && at <= file_size - 8; ++i) {
        uint8_t chunk[16];
        if (!read_at(file, at, chunk, 8u)) {
            break;
        }
        uint32_t size = aiff ? be32(chunk + 4) : le32(chunk + 4);
        long body = at + 8;
        uint64_t left = (uint64_t)(file_size - body);

        if (is(chunk, aiff ? "COMM" : "fmt ")) {
            known = aiff ? read_aiff_format(file, body, size, compressed, pcm)
                         : read_wav_format(file, body, size, pcm);
        } else if (is(chunk, "ds64") && size >= 16u && read_at(file, body, chunk, 16u)) {
            long_size = ((uint64_t)le32(chunk + 12) << 32) | le32(chunk + 8);
        } else if (is(chunk, aiff ? "SSND" : "data") && pcm->data == 0) {
            uint32_t skip = 0u;
            data_size = (size == 0xFFFFFFFFu && long_size > 0u) ? long_size : size;
            if (aiff) {
                if (!read_at(file, body, chunk, 8u) || size < 8u || be32(chunk) > size - 8u ||
                    be32(chunk) > left - 8u) {
                    return false;
                }
                skip = 8u + be32(chunk);
                data_size -= skip;
            } else if (size == 0u) {
                data_size = left; /* a recording that was never finished */
            }
            data_size = data_size < left - skip ? data_size : left - skip;
            pcm->data = body + (long)skip;
            size = skip + (uint32_t)data_size;
        } else if (is(chunk, "id3 ") || is(chunk, "ID3 ")) {
            pcm->id3 = body;
        } else if (!aiff && is(chunk, "LIST") && size >= 4u && size <= left &&
                   read_at(file, body, chunk, 4u) && is(chunk, "INFO")) {
            pcm->info = body + 4;
            pcm->info_end = body + (long)size;
        } else if (aiff && is(chunk, "NAME")) {
            pcm->name = at;
        } else if (aiff && is(chunk, "AUTH")) {
            pcm->author = at;
        }
        if (size >= left) {
            break;
        }
        at = body + (long)size + (long)(size & 1u);
    }

    if (!known || pcm->data == 0 || pcm->data > file_size || pcm->channels == 0u ||
        pcm->channels > 8u || pcm->rate == 0u || pcm->sample_bytes < 1u || pcm->sample_bytes > 4u ||
        ((pcm->format & PCM_FLOAT) && pcm->sample_bytes != 4u)) {
        return false;
    }
    uint64_t left = (uint64_t)(file_size - pcm->data);
    uint64_t frames = (data_size < left ? data_size : left) / (pcm->channels * pcm->sample_bytes);
    pcm->frames = (aiff && pcm->frames < frames) ? pcm->frames : frames;
    return true;
}
