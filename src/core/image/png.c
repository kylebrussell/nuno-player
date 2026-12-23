#include "image_private.h"

#include <string.h>

/* Decoded from top to bottom with one row in memory, plus the 32 KB of earlier
 * data that deflate refers back to. Checksums are not looked at. */

#define WINDOW_BYTES 32768u /* a power of two */
#define LOOK_BITS 9
#define MARGIN 8u /* zeros before a row, for the largest pixel */

typedef struct {
    uint16_t look[1 << LOOK_BITS]; /* length << 9 | symbol; 0 if the code is longer */
    uint16_t count[16];
    uint16_t symbols[288];
} Huffman;

typedef struct {
    ImageInput *in;
    uint32_t chunk_left; /* of the current IDAT */
    bool ended;          /* no more IDAT */

    uint32_t bits;       /* the next bit is the lowest */
    int bit_count;
    int padding;         /* zero bits supplied after the end */

    enum { BLOCK_HEADER, BLOCK_STORED, BLOCK_CODED, BLOCK_COPY } state;
    bool final;
    bool failed;
    uint32_t left;       /* of a stored block or a copy */
    uint32_t distance;
    uint32_t written;    /* where the next byte goes */
    bool wrapped;        /* the whole window holds data */
    uint8_t *window;
    Huffman literals, distances;
} Inflate;

typedef struct {
    Inflate inflate;
    ImageCanvas canvas;
    uint32_t width, height;
    uint8_t depth, colour;
    uint8_t palette[256][3];
    uint8_t alpha[256];
    int palette_size;
    bool keyed;          /* one colour is transparent */
    uint16_t key[3];
} Png;

enum { GREY = 0, RGB = 2, PALETTE = 3, GREY_ALPHA = 4, RGBA = 6 };

static uint32_t be32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* --- Inflate ---------------------------------------------------------- */

/* The compressed data can be spread over any number of IDAT chunks. */
static int next_byte(Inflate *z) {
    while (z->chunk_left == 0u) {
        uint8_t head[12]; /* checksum, then the next length and type */
        if (z->ended || !ImageInput_Read(z->in, head, sizeof(head)) ||
            memcmp(head + 8, "IDAT", 4u) != 0) {
            z->ended = true;
            return -1;
        }
        z->chunk_left = be32(head + 4);
    }
    z->chunk_left--;
    return ImageInput_Byte(z->in);
}

/* Afterwards there are at least 25 bits. */
static inline void refill(Inflate *z) {
    ImageInput *in = z->in;
    while (z->bit_count <= 24) {
        int byte;
        if (z->chunk_left > 0u && in->next < in->end) {
            z->chunk_left--;
            byte = *in->next++;
        } else {
            byte = next_byte(z);
        }
        if (byte < 0) {
            z->padding += 8;
            byte = 0;
        }
        z->bits |= (uint32_t)byte << z->bit_count;
        z->bit_count += 8;
    }
}

/* `count` is at most 16. Look at ran_out() before relying on the result. */
static inline uint32_t take_bits(Inflate *z, int count) {
    if (z->bit_count < count) {
        refill(z);
    }
    uint32_t value = z->bits & ((1u << count) - 1u);
    z->bits >>= count;
    z->bit_count -= count;
    return value;
}

/* Whether bits were taken that are not in the file. Remains true. */
static inline bool ran_out(Inflate *z) {
    z->failed |= z->bit_count < z->padding;
    return z->failed;
}

static bool build_huffman(Huffman *table, const uint8_t *lengths, int symbols) {
    uint16_t start[16], next[16];
    memset(table, 0, sizeof(*table));
    for (int i = 0; i < symbols; ++i) {
        table->count[lengths[i]]++;
    }
    table->count[0] = 0u;
    start[0] = next[0] = 0u;
    for (int length = 1; length < 16; ++length) {
        start[length] = (uint16_t)(start[length - 1] + table->count[length - 1]);
        next[length] = (uint16_t)((next[length - 1] + table->count[length - 1]) << 1);
        if ((uint32_t)next[length] + table->count[length] > (1u << length)) {
            return false; /* more codes than there can be */
        }
    }
    for (int i = 0; i < symbols; ++i) {
        int length = lengths[i];
        if (length == 0) {
            continue;
        }
        table->symbols[start[length]++] = (uint16_t)i;
        uint32_t code = next[length]++;
        if (length <= LOOK_BITS) {
            uint32_t reversed = 0u;
            for (int bit = 0; bit < length; ++bit) {
                reversed |= ((code >> bit) & 1u) << (length - 1 - bit);
            }
            for (; reversed < (1u << LOOK_BITS); reversed += 1u << length) {
                table->look[reversed] = (uint16_t)(length << 9 | i);
            }
        }
    }
    return true;
}

static inline uint32_t take_symbol(Inflate *z, const Huffman *table) {
    if (z->bit_count < 15) {
        refill(z);
    }
    uint32_t found = table->look[z->bits & ((1u << LOOK_BITS) - 1u)];
    if (found == 0u) {
        /* Codes of one length are consecutive numbers, so count through them. */
        int32_t code = 0, first = 0, index = 0;
        for (int length = 1; length < 16; ++length) {
            code |= (int32_t)(z->bits >> (length - 1)) & 1;
            int32_t count = table->count[length];
            if (code - first < count) {
                found = (uint32_t)length << 9 | table->symbols[index + code - first];
                break;
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        if (found == 0u) {
            z->failed = true;
            return 0u;
        }
    }
    (void)take_bits(z, (int)(found >> 9));
    return found & 0x1FFu;
}

static bool read_code_lengths(Inflate *z) {
    static const uint8_t order[19] = {
        16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
    };
    uint8_t lengths[320] = {0};
    int literals = (int)take_bits(z, 5) + 257;
    int distances = (int)take_bits(z, 5) + 1;
    int codes = (int)take_bits(z, 4) + 4;
    for (int i = 0; i < codes; ++i) {
        lengths[order[i]] = (uint8_t)take_bits(z, 3);
    }
    if (literals > 286 || distances > 30 || !build_huffman(&z->distances, lengths, 19)) {
        return false;
    }
    memset(lengths, 0, sizeof(lengths));
    for (int i = 0; i < literals + distances;) {
        uint32_t symbol = take_symbol(z, &z->distances);
        if (z->failed) {
            return false;
        }
        if (symbol < 16u) {
            lengths[i++] = (uint8_t)symbol;
            continue;
        }
        if (symbol == 16u && i == 0) {
            return false;
        }
        uint8_t value = symbol == 16u ? lengths[i - 1] : 0u;
        int repeat = symbol == 16u ? 3 + (int)take_bits(z, 2)
                   : symbol == 17u ? 3 + (int)take_bits(z, 3) : 11 + (int)take_bits(z, 7);
        if (i + repeat > literals + distances) {
            return false;
        }
        memset(lengths + i, value, (size_t)repeat);
        i += repeat;
    }
    return build_huffman(&z->literals, lengths, literals) &&
           build_huffman(&z->distances, lengths + literals, distances);
}

static void use_fixed_codes(Inflate *z) {
    uint8_t lengths[288];
    memset(lengths, 8, 144u);
    memset(lengths + 144, 9, 112u);
    memset(lengths + 256, 7, 24u);
    memset(lengths + 280, 8, 8u);
    (void)build_huffman(&z->literals, lengths, 288);
    memset(lengths, 5, 30u);
    (void)build_huffman(&z->distances, lengths, 30);
}

static void begin_block(Inflate *z) {
    if (z->final) {
        z->failed = true; /* the data ends before the picture does */
        return;
    }
    z->final = take_bits(z, 1) != 0u;
    switch (take_bits(z, 2)) {
        case 0u: {
            (void)take_bits(z, z->bit_count & 7);
            uint32_t length = take_bits(z, 16);
            z->failed |= (take_bits(z, 16) ^ length) != 0xFFFFu;
            z->left = length;
            z->state = BLOCK_STORED;
            break;
        }
        case 1u:
            use_fixed_codes(z);
            z->state = BLOCK_CODED;
            break;
        case 2u:
            z->failed |= !read_code_lengths(z);
            z->state = BLOCK_CODED;
            break;
        default:
            z->failed = true;
            break;
    }
}

static void begin_copy(Inflate *z, uint32_t symbol) {
    static const uint16_t lengths[29] = {
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31,
        35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258,
    };
    static const uint16_t distances[30] = {
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769,
        1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
    };
    symbol -= 257u;
    if (symbol > 28u) {
        z->failed = true;
        return;
    }
    int extra = (symbol < 8u || symbol == 28u) ? 0 : (int)(symbol >> 2) - 1;
    z->left = lengths[symbol] + take_bits(z, extra);
    symbol = take_symbol(z, &z->distances);
    if (symbol > 29u) {
        z->failed = true;
        return;
    }
    extra = symbol < 4u ? 0 : (int)(symbol >> 1) - 1;
    z->distance = distances[symbol] + take_bits(z, extra);
    if (z->distance > z->written && !z->wrapped) {
        z->failed = true; /* from before the start */
    }
    z->state = BLOCK_COPY;
}

/* `count` bytes were added to the window, at most up to its end. */
static inline void advance(Inflate *z, uint32_t count) {
    z->written += count;
    if (z->written == WINDOW_BYTES) {
        z->written = 0u;
        z->wrapped = true;
    }
}

/* The common case: literals with short codes. Returns how many there were. */
static size_t take_literals(Inflate *z, uint8_t *out, size_t bytes) {
    const uint16_t *look = z->literals.look;
    uint8_t *window = z->window + z->written;
    const size_t room = WINDOW_BYTES - z->written;
    const size_t most = bytes < room ? bytes : room;
    size_t done = 0u;
    uint32_t bits = z->bits;
    int bit_count = z->bit_count;
    while (done < most) {
        if (bit_count < LOOK_BITS) {
            z->bits = bits;
            z->bit_count = bit_count;
            refill(z);
            bits = z->bits;
            bit_count = z->bit_count;
        }
        uint32_t found = look[bits & ((1u << LOOK_BITS) - 1u)];
        int length = (int)(found >> 9);
        if (length == 0 || (found & 0x100u) != 0u || bit_count - length < z->padding) {
            break;
        }
        bits >>= length;
        bit_count -= length;
        out[done] = window[done] = (uint8_t)found;
        done++;
    }
    z->bits = bits;
    z->bit_count = bit_count;
    advance(z, (uint32_t)done);
    return done;
}

/* Produce `bytes` bytes; false if the data ends or makes no sense. */
static bool inflate(Inflate *z, uint8_t *out, size_t bytes) {
    while (bytes > 0u && !z->failed) {
        if (z->state == BLOCK_CODED) {
            size_t count = take_literals(z, out, bytes);
            out += count;
            bytes -= count;
            if (bytes == 0u) {
                break;
            }
            uint32_t symbol = take_symbol(z, &z->literals);
            if (ran_out(z)) {
                break;
            }
            if (symbol < 256u) {
                *out++ = z->window[z->written] = (uint8_t)symbol;
                advance(z, 1u);
                bytes--;
            } else if (symbol == 256u) {
                z->state = BLOCK_HEADER;
            } else {
                begin_copy(z, symbol);
                (void)ran_out(z);
            }
        } else if (z->state == BLOCK_COPY) {
            /* As far as neither end meets the end of the window. */
            uint32_t from = (z->written - z->distance) & (WINDOW_BYTES - 1u);
            uint32_t count = z->left < bytes ? z->left : (uint32_t)bytes;
            uint32_t room = WINDOW_BYTES - (from > z->written ? from : z->written);
            count = count < room ? count : room;
            const uint8_t *source = z->window + from;
            uint8_t *copy = z->window + z->written;
            for (uint32_t i = 0u; i < count; ++i) {
                *out++ = copy[i] = source[i]; /* one at a time: they may overlap */
            }
            bytes -= count;
            z->left -= count;
            advance(z, count);
            z->state = z->left > 0u ? BLOCK_COPY : BLOCK_CODED;
        } else if (z->state == BLOCK_STORED) {
            if (z->left == 0u) {
                z->state = BLOCK_HEADER;
                continue;
            }
            uint8_t byte = (uint8_t)take_bits(z, 8);
            if (ran_out(z)) {
                break;
            }
            *out++ = z->window[z->written] = byte;
            advance(z, 1u);
            bytes--;
            z->left--;
        } else {
            begin_block(z);
            (void)ran_out(z);
        }
    }
    return bytes == 0u;
}

/* --- Rows ------------------------------------------------------------- */

static uint8_t paeth(int a, int b, int c) {
    int pa = b - c, pb = a - c, pc = pa + pb;
    pa = pa < 0 ? -pa : pa;
    pb = pb < 0 ? -pb : pb;
    pc = pc < 0 ? -pc : pc;
    return (uint8_t)((pa <= pb && pa <= pc) ? a : pb <= pc ? b : c);
}

/* Undo the filter in place: `row` still holds the row above. A sample is
 * predicted from the same one of the pixels to its left (a), above it (b) and
 * above to the left (c). The pixel before the row must be there and zero. */
static bool read_row(Inflate *z, uint8_t *row, size_t bytes, size_t pixel_bytes) {
    uint8_t filter;
    if (!inflate(z, &filter, 1u) || filter > 4u) {
        return false;
    }
    if (filter < 2u) {
        if (!inflate(z, row, bytes)) {
            return false;
        }
        const uint8_t *left = row - pixel_bytes;
        for (size_t i = 0u; filter == 1u && i < bytes; ++i) {
            row[i] = (uint8_t)(row[i] + left[i]);
        }
        return true;
    }
    uint8_t corner[8] = {0}; /* c for the next pixel */
    uint8_t data[128];
    size_t count;
    for (size_t channel = 0u; bytes > 0u; bytes -= count, row += count) {
        count = bytes < sizeof(data) ? bytes : sizeof(data);
        if (!inflate(z, data, count)) {
            return false;
        }
        const uint8_t *left = row - pixel_bytes;
        if (filter == 2u) {
            for (size_t i = 0u; i < count; ++i) {
                row[i] = (uint8_t)(row[i] + data[i]);
            }
        } else if (filter == 3u) {
            for (size_t i = 0u; i < count; ++i) {
                row[i] = (uint8_t)(data[i] + (left[i] + row[i]) / 2);
            }
        } else {
            for (size_t i = 0u; i < count; ++i) {
                uint8_t above = row[i];
                row[i] = (uint8_t)(data[i] + paeth(left[i], above, corner[channel]));
                corner[channel] = above;
                channel = channel + 1u < pixel_bytes ? channel + 1u : 0u;
            }
        }
    }
    return true;
}

static uint8_t over_white(uint32_t value, uint32_t alpha) {
    uint32_t sum = value * alpha + 255u * (255u - alpha) + 128u;
    return (uint8_t)((sum + (sum >> 8)) >> 8);
}

/* Turn the visible part of a row into plain samples, one or three per pixel. */
static void convert_row(const Png *png, const uint8_t *row, uint32_t from, uint32_t count, uint8_t *out) {
    const uint32_t depth = png->depth;
    if (png->colour == PALETTE || depth < 8u) {
        const uint32_t mask = (1u << depth) - 1u;
        for (uint32_t x = from; x < from + count; ++x) {
            uint32_t bit = x * depth;
            uint32_t value = (uint32_t)(row[bit >> 3] >> (8u - depth - (bit & 7u))) & mask;
            if (png->colour == PALETTE) {
                /* Entries that are missing are black. */
                memcpy(out, png->palette[value], 3u);
                out += 3;
            } else {
                *out++ = (png->keyed && value == png->key[0]) ? 255u : (uint8_t)(value * 255u / mask);
            }
        }
        return;
    }

    const bool has_alpha = png->colour == GREY_ALPHA || png->colour == RGBA;
    const int colours = (png->colour == RGB || png->colour == RGBA) ? 3 : 1;
    const int step = (int)depth / 8;
    row += (size_t)from * (size_t)((colours + has_alpha) * step);
    if (depth == 8u && !has_alpha && !png->keyed) {
        memcpy(out, row, (size_t)count * (size_t)colours);
        return;
    }
    for (; count > 0u; --count) {
        uint32_t alpha = 255u;
        if (png->keyed) {
            bool same = true;
            for (int i = 0; i < colours; ++i) {
                uint32_t value = step == 2 ? (uint32_t)(row[2 * i] << 8 | row[2 * i + 1]) : row[i];
                same &= value == png->key[i];
            }
            alpha = same ? 0u : 255u;
        } else if (has_alpha) {
            alpha = row[colours * step]; /* the high byte is enough */
        }
        for (int i = 0; i < colours; ++i, row += step) {
            uint32_t value = row[0];
            if (step == 2) {
                value = (((uint32_t)row[0] << 8 | row[1]) * 255u + 32895u) >> 16;
            }
            *out++ = alpha == 255u ? (uint8_t)value : over_white(value, alpha);
        }
        row += has_alpha ? step : 0;
    }
}

/* --- Chunks ----------------------------------------------------------- */

static ImageResult read_header(Png *png, ImageInput *in) {
    uint8_t data[25]; /* length, type, contents, checksum */
    if (!ImageInput_Read(in, data, sizeof(data)) || be32(data) != 13u ||
        memcmp(data + 4, "IHDR", 4u) != 0) {
        return IMAGE_CORRUPT;
    }
    png->width = be32(data + 8);
    png->height = be32(data + 12);
    png->depth = data[16];
    png->colour = data[17];
    bool low = png->depth == 1u || png->depth == 2u || png->depth == 4u;
    bool known = png->depth == 8u ||
                 (low && (png->colour == GREY || png->colour == PALETTE)) ||
                 (png->depth == 16u && png->colour != PALETTE);
    if (png->width == 0u || png->height == 0u || !known || png->colour > RGBA ||
        png->colour == 1u || png->colour == 5u || data[18] != 0u || data[19] != 0u || data[20] > 1u) {
        return IMAGE_CORRUPT;
    }
    if (data[20] == 1u) {
        return IMAGE_UNSUPPORTED; /* interlaced */
    }
    return (png->width > IMAGE_MAX_SIDE || png->height > IMAGE_MAX_SIDE) ? IMAGE_TOO_LARGE : IMAGE_OK;
}

/* Read up to the start of the picture data. */
static ImageResult read_chunks(Png *png, ImageInput *in) {
    for (;;) {
        uint8_t head[8], data[768];
        if (!ImageInput_Read(in, head, sizeof(head))) {
            return IMAGE_CORRUPT;
        }
        uint32_t length = be32(head), used = 0u;
        if (memcmp(head + 4, "IDAT", 4u) == 0) {
            png->inflate.chunk_left = length;
            return (png->colour == PALETTE && png->palette_size == 0) ? IMAGE_CORRUPT : IMAGE_OK;
        }
        if (length > 0x7FFFFFFFu) {
            return IMAGE_CORRUPT;
        }
        if (memcmp(head + 4, "PLTE", 4u) == 0 && length <= 768u) {
            used = length;
            if (!ImageInput_Read(in, data, used)) {
                return IMAGE_CORRUPT;
            }
            png->palette_size = (int)(length / 3u);
            memcpy(png->palette, data, (size_t)png->palette_size * 3u);
        } else if (memcmp(head + 4, "tRNS", 4u) == 0 && length <= 256u) {
            used = length;
            if (!ImageInput_Read(in, data, used)) {
                return IMAGE_CORRUPT;
            }
            if (png->colour == PALETTE) {
                memcpy(png->alpha, data, used);
            } else if ((png->colour == GREY && used == 2u) || (png->colour == RGB && used == 6u)) {
                for (uint32_t i = 0u; i < used / 2u; ++i) {
                    png->key[i] = (uint16_t)(data[2u * i] << 8 | data[2u * i + 1u]);
                }
                png->keyed = true;
            }
        }
        if (!ImageInput_Skip(in, (size_t)(length - used) + 4u)) {
            return IMAGE_CORRUPT;
        }
    }
}

/* --- Entry point ------------------------------------------------------ */

ImageResult ImagePng_Decode(ImageInput *in, ImageWork *work, uint16_t *out, int size) {
    static const uint8_t channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
    Png *png = ImageWork_Take(work, sizeof(*png));
    if (!png) {
        return IMAGE_TOO_LARGE;
    }
    memset(png->alpha, 255, sizeof(png->alpha));
    ImageResult result = read_header(png, in);
    if (result == IMAGE_OK) {
        result = read_chunks(png, in);
    }
    if (result != IMAGE_OK) {
        return result;
    }
    for (int i = 0; i < png->palette_size; ++i) {
        for (int c = 0; c < 3; ++c) {
            png->palette[i][c] = over_white(png->palette[i][c], png->alpha[i]);
        }
    }

    ImageCanvas *canvas = &png->canvas;
    const bool grey = png->colour == GREY || png->colour == GREY_ALPHA;
    const int planes = grey ? 1 : 3;
    const uint32_t crop = png->width < png->height ? png->width : png->height;
    for (int i = 0; i < planes; ++i) {
        ImageAxis_Init(&canvas->plane[i].across, png->width, crop, size, 1u, 1u);
        ImageAxis_Init(&canvas->plane[i].down, png->height, crop, size, 1u, 1u);
    }
    const uint32_t from = ImageAxis_Span(&canvas->plane[0].across, 0).first;
    const uint32_t count = ImageAxis_Span(&canvas->plane[0].across, size - 1).last + 1u - from;
    const uint32_t top = ImageAxis_Span(&canvas->plane[0].down, 0).first;

    const uint32_t pixel_bits = (uint32_t)channels[png->colour] * png->depth;
    const size_t row_bytes = ((size_t)png->width * pixel_bits + 7u) / 8u;
    const size_t pixel_bytes = pixel_bits < 8u ? 1u : pixel_bits / 8u;
    uint8_t *samples = ImageWork_Take(work, (size_t)count * (size_t)planes);
    uint8_t *row = ImageWork_Take(work, MARGIN + row_bytes);
    png->inflate.window = ImageWork_Take(work, WINDOW_BYTES);
    if (!samples || !row || !png->inflate.window ||
        !ImageCanvas_Init(canvas, work, planes, grey ? IMAGE_GREY : IMAGE_RGB, out, size)) {
        return IMAGE_TOO_LARGE;
    }
    row += MARGIN;
    for (int i = 0; i < planes; ++i) {
        ImageScaler_SetRows(&canvas->plane[i], size, samples + i, 0u, planes, from, 0u, 1u);
    }

    Inflate *z = &png->inflate;
    z->in = in;
    (void)take_bits(z, 16); /* window size and level: nothing we need */
    bool ended = false;
    for (uint32_t y = 0u; !ImageCanvas_IsDone(canvas) && ImageInput_KeepGoing(in); ++y) {
        if (!ended && !read_row(z, row, row_bytes, pixel_bytes)) {
            if (y <= top) {
                return IMAGE_CORRUPT; /* nothing to show */
            }
            ended = true;
            memset(samples, 255, (size_t)count * (size_t)planes);
        }
        if (!ended && y >= top) {
            convert_row(png, row, from, count, samples);
        }
        bool complete = true;
        while (complete && !ImageCanvas_IsDone(canvas)) {
            for (int i = 0; i < planes; ++i) {
                complete &= ImageScaler_Advance(&canvas->plane[i], size, y + 1u);
            }
            if (complete) {
                ImageCanvas_WriteRow(canvas);
            }
        }
    }
    return IMAGE_OK;
}
