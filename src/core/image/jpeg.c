#include "image_private.h"

#include <string.h>

/*
 * How the picture gets from the file to the canvas depends on the scans:
 *
 *   One scan with everything (most files): each row of blocks is turned into
 *   samples and drawn at once.
 *
 *   One scan per component: all samples are kept until the last scan is in.
 *
 *   Progressive: the coefficients are kept, at a reduced precision if memory
 *   is short, and turned into samples while drawing.
 *
 * Every component is scaled to the output size by itself, so chroma needs no
 * separate enlarging. Blocks outside the square that is shown are not kept.
 */

#define MARKER_EOI 0xD9

/* Reductions, from all 8 x 8 pixels of a block to one pixel for 4 x 4 blocks. */
#define LEVEL_ONE_PIXEL 3
#define LEVEL_MAX 5

#define UNSEEN 0xFFu /* a coefficient of which no scan has arrived */

#define LOOK_BITS 9

typedef struct {
    uint16_t look[1 << LOOK_BITS]; /* length << 8 | symbol; 0 if the code is longer */
    uint32_t limit[17];            /* end of the codes of each length, as 16 bits */
    int32_t offset[17];            /* from a code to its place in `symbols` */
    uint8_t symbols[256];
    bool defined;
} Huffman;

typedef struct {
    uint8_t id, h, v;
    uint8_t quant_id, dc_id, ac_id;
    bool seen; /* in a scan */

    /* The reduction: n x n pixels from a block, or, when n is 1, one pixel for
     * (1 << merge) blocks each way. */
    int level;
    int n;
    int merge;

    /* A unit is a block, or those blocks that are merged. */
    uint32_t blocks_x, blocks_y;
    uint32_t unit_x, unit_y; /* the first ones that are kept */
    uint32_t units_x, units_y;

    uint8_t *samples; /* a ring of rows */
    size_t stride;
    uint32_t ring_rows;
    uint32_t ready;   /* rows that can be drawn, counted from the top of the picture */

    uint8_t *dc;      /* NULL if samples are made at once */
    uint16_t stream;  /* AC coefficients */
    CoefReader reader; /* of the stream, while drawing */
    uint8_t shift[64]; /* low bits still missing, or UNSEEN */
    bool refine;      /* later scans can still add precision */

    int32_t predicted;
    uint16_t quant[64]; /* zigzag order */
} Component;

typedef struct {
    uint32_t window; /* the next bit is at the top */
    int count;
} Bits;

typedef struct {
    ImageInput *in;
    ImageWork *work;
    ImageCanvas canvas;
    ImageWork canvas_work;

    uint32_t width, height;
    uint8_t h_max, v_max;
    bool progressive;
    bool jfif;
    int adobe; /* the transform it names, or -1 */
    int components;
    Component component[IMAGE_MAX_PLANES];
    bool planned; /* reductions chosen and memory shared out */
    bool drawn;
    uint32_t good_blocks; /* decoded and visible */

    Huffman dc_table[4], ac_table[4];
    uint16_t quant[4][64];
    bool quant_defined[4];
    uint32_t restart_interval;
    uint32_t segment_left;

    /* The scan being read. */
    Component *scan[IMAGE_MAX_PLANES];
    int scan_components;
    int first, last, high, low; /* Ss, Se, Ah, Al */
    Bits bits;
    int padding;           /* zero bits supplied after the end of the data */
    int marker;            /* one that was found, or 0 */
    uint32_t restart_left; /* MCUs */
    uint32_t end_of_band;  /* blocks with nothing more in them */
    bool lost;             /* nothing usable until the next restart marker */
    bool over;             /* ... or until the end of the scan */

    int32_t block[64]; /* natural order */
    CoefBlock coefs, spare;
    CoefStore store;
    CoefFormat from, to, before, after;
} Jpeg;

static const uint8_t natural[64] = {
     0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

/* --- Huffman codes and bits ------------------------------------------- */

static bool build_huffman(Huffman *table, const uint8_t counts[16]) {
    memset(table->look, 0, sizeof(table->look));
    uint32_t code = 0u;
    int32_t index = 0;
    for (int length = 1; length <= 16; ++length) {
        uint32_t count = counts[length - 1];
        table->offset[length] = index - (int32_t)code;
        if (code + count > (1u << length)) {
            return false;
        }
        if (length <= LOOK_BITS) {
            uint32_t copies = 1u << (LOOK_BITS - length);
            uint16_t *look = &table->look[code * copies];
            for (uint32_t i = 0u; i < count * copies; ++i) {
                look[i] = (uint16_t)((uint32_t)(length << 8) |
                                     table->symbols[(uint32_t)index + i / copies]);
            }
        }
        index += (int32_t)count;
        code += count;
        table->limit[length] = code << (16 - length);
        code <<= 1;
    }
    table->defined = true;
    return true;
}

/* A code that is longer than LOOK_BITS. Length << 8 | symbol, or 0. */
static uint32_t find_long_code(const Huffman *table, uint32_t window) {
    uint32_t code = window >> 16;
    for (int length = LOOK_BITS + 1; length <= 16; ++length) {
        if (code < table->limit[length]) {
            uint32_t index = (code >> (16 - length)) + (uint32_t)table->offset[length];
            return (uint32_t)(length << 8) | table->symbols[index & 0xFFu];
        }
    }
    return 0u;
}

/* Add one byte. Those that are 0xFF are followed by a zero. Anything else is a
 * marker, which ends the data; after it come zeros. */
static Bits refill_special(Jpeg *jpeg, Bits bits) {
    int byte = -1;
    if (jpeg->marker == 0) {
        byte = ImageInput_Byte(jpeg->in);
        if (byte == 0xFF) {
            int code;
            do {
                code = ImageInput_Byte(jpeg->in);
            } while (code == 0xFF);
            if (code != 0) {
                jpeg->marker = code > 0 ? code : MARKER_EOI;
                byte = -1;
            }
        } else if (byte < 0) {
            jpeg->marker = MARKER_EOI;
        }
    }
    if (byte < 0) {
        jpeg->padding += 8;
        byte = 0;
    }
    bits.window |= (uint32_t)byte << (24 - bits.count);
    bits.count += 8;
    return bits;
}

/* Call with less than 25 bits; afterwards there are at least that many. */
static inline Bits refill(Jpeg *jpeg, Bits bits) {
    ImageInput *in = jpeg->in;
    if (jpeg->marker == 0 && in->end - in->next >= 4) {
        const uint8_t *p = in->next;
        uint32_t word = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
        if (((~word - 0x01010101u) & word & 0x80808080u) == 0u) { /* no 0xFF in it */
            /* Part of a byte may be added too early. Adding it again later does
             * no harm. */
            int bytes = (32 - bits.count) >> 3;
            bits.window |= word >> bits.count;
            bits.count += 8 * bytes;
            in->next = p + bytes;
            return bits;
        }
    }
    while (bits.count <= 24) {
        bits = refill_special(jpeg, bits);
    }
    return bits;
}

/* From 1 to 16 bits. */
static inline uint32_t take(Bits *bits, int count) {
    uint32_t value = bits->window >> (32 - count);
    bits->window <<= count;
    bits->count -= count;
    return value;
}

/* The next symbol, or -1. Needs 16 bits. */
static inline int take_symbol(Bits *bits, const Huffman *table) {
    uint32_t found = table->look[bits->window >> (32 - LOOK_BITS)];
    if (found == 0u) {
        found = find_long_code(table, bits->window);
        if (found == 0u) {
            return -1;
        }
    }
    int length = (int)(found >> 8);
    bits->window <<= length;
    bits->count -= length;
    return (int)(found & 0xFFu);
}

/* A number of `size` bits, 1 to 15, of which a leading 0 means negative. */
static inline int32_t take_signed(Bits *bits, int size) {
    int32_t value = (int32_t)take(bits, size);
    return value < (1 << (size - 1)) ? value - (1 << size) + 1 : value;
}

/* --- Reductions and memory -------------------------------------------- */

static void set_level(Component *c, int level) {
    c->level = level;
    c->n = level < LEVEL_ONE_PIXEL ? 8 >> level : 1;
    c->merge = level > LEVEL_ONE_PIXEL ? level - LEVEL_ONE_PIXEL : 0;
}

static uint32_t shorter_side(const Jpeg *jpeg) {
    return jpeg->width < jpeg->height ? jpeg->width : jpeg->height;
}

/* The strongest reduction that leaves at least `size` samples each way. */
static int choose_level(const Jpeg *jpeg, const Component *c, int size) {
    int level = LEVEL_ONE_PIXEL;
    while (level > 0 &&
           (shorter_side(jpeg) * c->h * (8u >> level) < (uint32_t)size * 8u * jpeg->h_max ||
            shorter_side(jpeg) * c->v * (8u >> level) < (uint32_t)size * 8u * jpeg->v_max)) {
        level--;
    }
    return level;
}

/* Samples along the picture in the coarser direction, up to a common factor. */
static uint32_t detail(const Jpeg *jpeg, const Component *c) {
    uint32_t across = c->h * (12u / jpeg->h_max), down = c->v * (12u / jpeg->v_max);
    return ((across < down ? across : down) * (uint32_t)c->n * 4u) >> c->merge;
}

/* The component to take detail away from first: the one with the most, and
 * chroma rather than luma. NULL if none can go beyond `max_level`. */
static Component *finest(Jpeg *jpeg, int max_level) {
    Component *found = NULL;
    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        if (c->level < max_level && (!found || detail(jpeg, c) >= detail(jpeg, found))) {
            found = c;
        }
    }
    return found;
}

/* Which units along one direction are needed: those under the crop, and one
 * more at each end because enlarging looks at neighbours. */
static void choose_units(uint32_t side, uint32_t crop, uint32_t factor, uint32_t factor_max,
                         int merge, uint32_t *first, uint32_t *count) {
    uint32_t divisor = (8u * factor_max) << merge;
    uint32_t start = (side - crop) / 2u;
    uint32_t total = (side * factor + divisor - 1u) / divisor;
    uint32_t from = start * factor / divisor;
    uint32_t to = (start + crop + 1u) * factor / divisor + 2u; /* past the last one */
    from = from > 0u ? from - 1u : 0u;
    to = to < total ? to : total;
    *first = from;
    *count = to - from;
}

static void measure(const Jpeg *jpeg, Component *c) {
    uint32_t crop = shorter_side(jpeg);
    c->blocks_x = (jpeg->width * c->h + 8u * jpeg->h_max - 1u) / (8u * jpeg->h_max);
    c->blocks_y = (jpeg->height * c->v + 8u * jpeg->v_max - 1u) / (8u * jpeg->v_max);
    choose_units(jpeg->width, crop, c->h, jpeg->h_max, c->merge, &c->unit_x, &c->units_x);
    choose_units(jpeg->height, crop, c->v, jpeg->v_max, c->merge, &c->unit_y, &c->units_y);
}

typedef enum {
    DRAW_AT_ONCE,
    KEEP_SAMPLES,
    KEEP_COEFFICIENTS,
} Plan;

/* Bytes of DC values: 12 bits each, or 16 where they are sums. */
static size_t dc_bytes(const Component *c) {
    size_t units = (size_t)c->units_x * c->units_y;
    return c->merge > 0 ? units * 2u : (units * 3u + 1u) / 2u;
}

static bool keeps_dc(const Component *c, Plan plan) {
    return plan == KEEP_COEFFICIENTS || (plan == KEEP_SAMPLES && c->merge > 0);
}

static uint32_t sample_rows(const Component *c, Plan plan) {
    if (keeps_dc(c, plan)) {
        return (uint32_t)c->n;
    }
    /* When drawing at once, the canvas can lag behind by less than one MCU. */
    return (uint32_t)c->n * (plan == KEEP_SAMPLES ? c->units_y : 2u * c->v);
}

static size_t bytes_needed(Jpeg *jpeg, Plan plan) {
    size_t total = 0u;
    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        measure(jpeg, c);
        total += (size_t)c->units_x * (size_t)c->n * sample_rows(c, plan) + 8u;
        total += keeps_dc(c, plan) ? dc_bytes(c) + 8u : 0u;
    }
    return total;
}

static ImageColour choose_colour(const Jpeg *jpeg) {
    const Component *c = jpeg->component;
    if (jpeg->components == 1) {
        return IMAGE_GREY;
    }
    if (jpeg->components == 4) {
        return jpeg->adobe == 2 ? IMAGE_YCCK : jpeg->adobe >= 0 ? IMAGE_CMYK : IMAGE_CMYK_INVERTED;
    }
    bool named_rgb = c[0].id == 'R' && c[1].id == 'G' && c[2].id == 'B';
    return jpeg->adobe == 0 || (jpeg->adobe < 0 && !jpeg->jfif && named_rgb) ? IMAGE_RGB : IMAGE_YCC;
}

/* Choose the reductions and share out the memory, at the first scan. */
static ImageResult make_plan(Jpeg *jpeg, Plan plan) {
    ImageWork *work = jpeg->work;
    const int size = jpeg->canvas.size;

    /* For the canvas, which can only be set up when the reductions are final. */
    size_t canvas_bytes = (size_t)jpeg->components * ((size_t)size * 16u + 32u);
    jpeg->canvas_work.next = ImageWork_Take(work, canvas_bytes);
    if (!jpeg->canvas_work.next) {
        return IMAGE_TOO_LARGE;
    }
    jpeg->canvas_work.left = canvas_bytes;

    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        set_level(c, choose_level(jpeg, c, size));
        memset(c->shift, UNSEEN, sizeof(c->shift));
        c->stream = COEF_NONE;
        c->refine = true;
    }
    while (bytes_needed(jpeg, plan) > work->left) {
        Component *c = finest(jpeg, plan == DRAW_AT_ONCE ? LEVEL_ONE_PIXEL : LEVEL_MAX);
        if (!c) {
            return IMAGE_TOO_LARGE;
        }
        set_level(c, c->level + 1);
    }

    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        c->stride = (size_t)c->units_x * (size_t)c->n;
        c->ring_rows = sample_rows(c, plan);
        c->samples = ImageWork_Take(work, c->stride * c->ring_rows);
        c->dc = keeps_dc(c, plan) ? ImageWork_Take(work, dc_bytes(c)) : NULL;
        if (!c->samples || (keeps_dc(c, plan) && !c->dc)) {
            return IMAGE_TOO_LARGE;
        }
        memset(c->samples, 128, c->stride * c->ring_rows);
        c->ready = c->unit_y * (uint32_t)c->n;
        if (!c->dc && plan == KEEP_SAMPLES) {
            c->ready += c->ring_rows;
        }
    }
    if (plan == KEEP_COEFFICIENTS) {
        CoefStore_Init(&jpeg->store, work->next, work->left);
    }
    jpeg->planned = true;
    return IMAGE_OK;
}

static bool open_canvas(Jpeg *jpeg) {
    ImageCanvas *canvas = &jpeg->canvas;
    uint32_t crop = shorter_side(jpeg);
    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        if (c->dc) { /* the reduction may have changed since the plan */
            c->stride = (size_t)c->units_x * (size_t)c->n;
            c->ring_rows = (uint32_t)c->n;
            c->ready = c->unit_y * (uint32_t)c->n;
        }
        ImageAxis_Init(&canvas->plane[i].across, jpeg->width, crop, canvas->size,
                       (uint32_t)(c->h * c->n), (8u * jpeg->h_max) << c->merge);
        ImageAxis_Init(&canvas->plane[i].down, jpeg->height, crop, canvas->size,
                       (uint32_t)(c->v * c->n), (8u * jpeg->v_max) << c->merge);
    }
    if (!ImageCanvas_Init(canvas, &jpeg->canvas_work, jpeg->components, choose_colour(jpeg),
                          canvas->out, canvas->size)) {
        return false;
    }
    for (int i = 0; i < jpeg->components; ++i) {
        const Component *c = &jpeg->component[i];
        ImageScaler_SetRows(&canvas->plane[i], canvas->size, c->samples, c->stride, 1,
                            c->unit_x * (uint32_t)c->n, c->unit_y * (uint32_t)c->n, c->ring_rows);
    }
    return true;
}

/* --- Restart intervals ------------------------------------------------ */

static void begin_segment(Jpeg *jpeg) {
    jpeg->bits = (Bits){ 0u, 0 };
    jpeg->padding = 0;
    jpeg->restart_left = jpeg->restart_interval;
    jpeg->end_of_band = 0u;
    jpeg->lost = false;
    for (int i = 0; i < jpeg->scan_components; ++i) {
        jpeg->scan[i]->predicted = 0;
    }
}

/* Skip whatever is left up to the next marker. Restart markers count. */
static int find_marker(Jpeg *jpeg) {
    int marker = jpeg->marker;
    jpeg->marker = 0;
    while (marker == 0) {
        int byte;
        do {
            byte = ImageInput_Byte(jpeg->in);
        } while (byte >= 0 && byte != 0xFF);
        while (byte == 0xFF) {
            byte = ImageInput_Byte(jpeg->in);
        }
        marker = byte < 0 ? MARKER_EOI : byte;
    }
    return marker;
}

/* Call before every MCU: goes on to the next restart interval when it is due. */
static void count_mcu(Jpeg *jpeg) {
    if (jpeg->restart_interval == 0u) {
        jpeg->over = jpeg->lost;
    } else if (jpeg->restart_left-- == 0u && !jpeg->over) {
        int marker = find_marker(jpeg);
        if ((marker & ~7) == 0xD0) {
            begin_segment(jpeg);
            jpeg->restart_left--;
        } else {
            jpeg->marker = marker; /* for whoever reads on after the scan */
            jpeg->lost = jpeg->over = true;
        }
    }
}

/* Store the bit position after a block; if that is past the end of the data,
 * the block was made up. */
static bool end_block(Jpeg *jpeg, Bits bits, bool ok) {
    jpeg->bits = bits;
    jpeg->lost = !ok || bits.count < jpeg->padding;
    return !jpeg->lost;
}

/* --- DC values that wait for a later scan ----------------------------- */

static bool is_inside(const Component *c, uint32_t bx, uint32_t by) {
    /* Unsigned, so that units before the first one are out of range too. */
    return (bx >> c->merge) - c->unit_x < c->units_x && (by >> c->merge) - c->unit_y < c->units_y;
}

static int32_t limit_dc(int32_t value, int32_t limit) {
    return value < -limit ? -limit : value >= limit ? limit - 1 : value;
}

static int32_t get_dc(const Component *c, size_t index) {
    if (c->merge > 0) {
        const uint8_t *at = c->dc + 2u * index;
        int32_t sum = at[0] | at[1] << 8;
        return sum >= 32768 ? sum - 65536 : sum;
    }
    const uint8_t *at = c->dc + index * 3u / 2u;
    int32_t value = (index & 1u) ? at[0] >> 4 | at[1] << 4 : at[0] | (at[1] & 0x0F) << 8;
    return value >= 2048 ? value - 4096 : value;
}

/* All scans add up, so merged blocks need only their sum. */
static void add_dc(Component *c, uint32_t bx, uint32_t by, int32_t value) {
    size_t index = ((size_t)(by >> c->merge) - c->unit_y) * c->units_x + (bx >> c->merge) - c->unit_x;
    value = limit_dc(value, 2048);
    if (c->merge > 0) {
        uint8_t *at = c->dc + 2u * index;
        uint32_t sum = (uint32_t)limit_dc(get_dc(c, index) + value, 32768);
        at[0] = (uint8_t)sum;
        at[1] = (uint8_t)(sum >> 8);
        return;
    }
    uint8_t *at = c->dc + index * 3u / 2u;
    uint32_t sum = (uint32_t)limit_dc(get_dc(c, index) + value, 2048) & 0xFFFu;
    if (index & 1u) {
        at[0] = (uint8_t)((at[0] & 0x0Fu) | sum << 4);
        at[1] = (uint8_t)(sum >> 4);
    } else {
        at[0] = (uint8_t)sum;
        at[1] = (uint8_t)((at[1] & 0xF0u) | sum >> 8);
    }
}

/* --- Scans ------------------------------------------------------------ */

static uint8_t *block_samples(const Component *c, uint32_t bx, uint32_t by) {
    uint32_t row = ((by - c->unit_y) * (uint32_t)c->n) % c->ring_rows;
    return c->samples + row * c->stride + (bx - c->unit_x) * (size_t)c->n;
}

/* `last` is the position of the last coefficient that is not zero. */
static void make_samples(const Jpeg *jpeg, const Component *c, uint8_t *out, int last) {
    if (last > 0 || c->n < 4) {
        ImageJpeg_InverseDct(jpeg->block, c->n, out, c->stride);
        return;
    }
    uint8_t sample;
    ImageJpeg_InverseDct(jpeg->block, 1, &sample, 1u);
    const uint32_t flat = sample * 0x01010101u;
    for (int y = 0; y < c->n; ++y, out += c->stride) {
        for (int x = 0; x < c->n; x += 4) {
            memcpy(out + x, &flat, 4u);
        }
    }
}

/* Clear the part of a block that the reduction looks at. (The C library for
 * small devices has a slow memset, and compilers turn plain loops into it.) */
static void clear_block(int32_t *block, int rows) {
    for (; rows > 0; --rows, block += 8) {
        block[0] = block[1] = block[2] = block[3] = 0;
        block[4] = block[5] = block[6] = block[7] = 0;
    }
}

/* The last position, in zigzag order, among the lowest n x n frequencies. */
static int last_needed(int n) {
    return n == 8 ? 63 : n == 4 ? 24 : n == 2 ? 4 : 0;
}

static void read_sequential_block(Jpeg *jpeg, Component *c, uint32_t bx, uint32_t by) {
    const Huffman *ac = &jpeg->ac_table[c->ac_id];
    const uint16_t *quant = c->quant;
    const bool inside = is_inside(c, bx, by);
    const int needed = inside ? last_needed(c->n) : 0;
    int32_t *block = jpeg->block;
    Bits bits = jpeg->bits.count < 16 ? refill(jpeg, jpeg->bits) : jpeg->bits;

    int size = take_symbol(&bits, &jpeg->dc_table[c->dc_id]);
    if (size < 0 || size > 15) {
        (void)end_block(jpeg, bits, false);
        return;
    }
    if (size > 0) {
        bits = bits.count < size ? refill(jpeg, bits) : bits;
        c->predicted = (int16_t)(c->predicted + take_signed(&bits, size));
    }
    clear_block(block, c->n);
    block[0] = c->predicted * (int32_t)quant[0];

    int last = 0, symbol = 0;
    for (int k = 1; k <= 63; ++k) {
        bits = bits.count < 16 ? refill(jpeg, bits) : bits;
        symbol = take_symbol(&bits, ac);
        size = symbol & 15;
        if (symbol < 0 || (size == 0 && symbol != 0xF0)) {
            break;
        }
        k += symbol >> 4;
        bits = bits.count < size ? refill(jpeg, bits) : bits;
        if (k <= needed && size > 0) {
            block[natural[k]] = take_signed(&bits, size) * (int32_t)quant[k];
            last = k;
        } else {
            bits.window <<= size;
            bits.count -= size;
        }
    }

    if (end_block(jpeg, bits, symbol >= 0) && inside) {
        jpeg->good_blocks++;
        if (c->dc) {
            add_dc(c, bx, by, c->predicted);
        } else {
            make_samples(jpeg, c, block_samples(c, bx, by), last);
        }
    }
}

static void read_dc_block(Jpeg *jpeg, Component *c, uint32_t bx, uint32_t by) {
    Bits bits = jpeg->bits.count < 16 ? refill(jpeg, jpeg->bits) : jpeg->bits;
    int32_t value;
    bool ok = true;
    if (jpeg->high > 0) {
        value = take(&bits, 1) ? 1 << jpeg->low : 0;
    } else {
        int size = take_symbol(&bits, &jpeg->dc_table[c->dc_id]);
        ok = size >= 0 && size <= 15;
        if (ok && size > 0) {
            bits = bits.count < size ? refill(jpeg, bits) : bits;
            c->predicted = (int16_t)(c->predicted + take_signed(&bits, size));
        }
        value = c->predicted * (1 << jpeg->low);
    }
    if (end_block(jpeg, bits, ok) && is_inside(c, bx, by)) {
        jpeg->good_blocks++;
        add_dc(c, bx, by, value);
    }
}

/* Draw as far as the samples reach. True when the picture is complete. */
static bool draw(Jpeg *jpeg) {
    ImageCanvas *canvas = &jpeg->canvas;
    while (!ImageCanvas_IsDone(canvas)) {
        bool complete = true;
        for (int i = 0; i < jpeg->components; ++i) {
            complete &= ImageScaler_Advance(&canvas->plane[i], canvas->size, jpeg->component[i].ready);
        }
        if (!complete) {
            return false;
        }
        ImageCanvas_WriteRow(canvas);
    }
    return true;
}

typedef void (*ReadBlock)(Jpeg *jpeg, Component *c, uint32_t bx, uint32_t by);

/* Get room for one row of MCUs. What is missing in the end stays grey. */
static void clear_samples(Component *c, uint32_t by, uint32_t rows) {
    for (; rows > 0u; --rows, ++by) {
        if (by - c->unit_y < c->units_y) {
            memset(block_samples(c, c->unit_x, by), 128, c->stride * (size_t)c->n);
        }
    }
}

/* Read a scan of any kind but progressive AC. The blocks of a component that is
 * alone in its scan come in plain rows, without those that only fill up MCUs. */
static void read_mcus(Jpeg *jpeg, ReadBlock read_block, bool draw_at_once) {
    const bool alone = jpeg->scan_components == 1;
    const uint32_t mcu_width = 8u * jpeg->h_max, mcu_height = 8u * jpeg->v_max;
    uint32_t columns = alone ? jpeg->scan[0]->blocks_x : (jpeg->width + mcu_width - 1u) / mcu_width;
    uint32_t rows = alone ? jpeg->scan[0]->blocks_y : (jpeg->height + mcu_height - 1u) / mcu_height;

    for (uint32_t my = 0u; my < rows && ImageInput_KeepGoing(jpeg->in); ++my) {
        for (int i = 0; draw_at_once && i < jpeg->scan_components; ++i) {
            Component *c = jpeg->scan[i];
            uint32_t v = alone ? 1u : c->v;
            clear_samples(c, my * v, v);
            c->ready = (my + 1u) * v * (uint32_t)c->n;
        }
        for (uint32_t mx = 0u; mx < columns && !jpeg->over; ++mx) {
            count_mcu(jpeg);
            for (int i = 0; i < jpeg->scan_components; ++i) {
                Component *c = jpeg->scan[i];
                uint32_t h = alone ? 1u : c->h, v = alone ? 1u : c->v;
                for (uint32_t b = 0u; b < h * v && !jpeg->lost; ++b) {
                    uint32_t bx = mx * h + b % h, by = my * v + b / h;
                    read_block(jpeg, c, bx, by);
                }
            }
        }
        if (draw_at_once ? draw(jpeg) : jpeg->over) {
            return;
        }
    }
}

/* --- Progressive AC scans --------------------------------------------- */

static void describe(const Component *c, CoefFormat *format) {
    for (int k = 1; k < 64; ++k) {
        bool wanted = (natural[k] & 7) < c->n && (natural[k] >> 3) < c->n;
        bool unfinished = c->shift[k] != 0u && c->shift[k] != UNSEEN;
        format->shift[k] = c->shift[k] == UNSEEN ? 0u : c->shift[k];
        format->use[0][k] = c->refine && unfinished ? COEF_MARK : COEF_DROP;
        format->use[1][k] = wanted ? COEF_KEEP : format->use[0][k];
    }
}

static bool read_first_ac(Jpeg *jpeg, const Huffman *table) {
    int32_t *value = jpeg->coefs.value;
    if (jpeg->end_of_band > 0u) {
        jpeg->end_of_band--;
        return true;
    }
    Bits bits = jpeg->bits;
    int symbol = 0;
    for (int k = jpeg->first; k <= jpeg->last; ++k) {
        bits = bits.count < 16 ? refill(jpeg, bits) : bits;
        symbol = take_symbol(&bits, table);
        if (symbol < 0) {
            break;
        }
        int run = symbol >> 4, size = symbol & 15;
        if (size == 0 && run < 15) {
            bits = bits.count < run ? refill(jpeg, bits) : bits;
            jpeg->end_of_band = (1u << run) - 1u + (run > 0 ? take(&bits, run) : 0u);
            break;
        }
        k += run;
        if (size > 0) {
            bits = bits.count < size ? refill(jpeg, bits) : bits;
            int32_t found = take_signed(&bits, size);
            if (k <= jpeg->last) {
                value[k] = found * (1 << jpeg->low);
                jpeg->coefs.last = k > jpeg->coefs.last ? k : jpeg->coefs.last;
            }
        }
    }
    if (!end_block(jpeg, bits, symbol >= 0)) {
        for (int k = jpeg->first; k <= jpeg->last; ++k) {
            value[k] = 0;
        }
        return false;
    }
    return true;
}

/* Move on from position k, past `zeros` coefficients that are zero, to the next
 * one that is. Those that are not zero have a bit here that refines them. */
static inline int refine_values(Jpeg *jpeg, Bits *bits, int k, int end, int zeros) {
    int32_t *value = jpeg->coefs.value;
    const int32_t one = 1 << jpeg->low;
    for (; k <= end; ++k) {
        if (value[k] == 0) {
            if (zeros-- == 0) {
                break;
            }
            continue;
        }
        *bits = bits->count < 1 ? refill(jpeg, *bits) : *bits;
        if (take(bits, 1)) {
            value[k] += value[k] > 0 ? one : -one;
        }
    }
    return k;
}

static bool refine_ac(Jpeg *jpeg, const Huffman *table) {
    CoefBlock *block = &jpeg->coefs;
    Bits bits = jpeg->bits;
    int k = jpeg->first, symbol = 0;
    while (jpeg->end_of_band == 0u && k <= jpeg->last) {
        bits = bits.count < 17 ? refill(jpeg, bits) : bits;
        symbol = take_symbol(&bits, table);
        if (symbol < 0) {
            break;
        }
        int zeros = symbol >> 4;
        if ((symbol & 15) == 0 && zeros < 15) {
            bits = bits.count < zeros ? refill(jpeg, bits) : bits;
            jpeg->end_of_band = (1u << zeros) + (zeros > 0 ? take(&bits, zeros) : 0u);
            break;
        }
        int32_t found = 0;
        if ((symbol & 15) != 0) {
            found = take(&bits, 1) ? 1 << jpeg->low : -(1 << jpeg->low);
        }
        k = refine_values(jpeg, &bits, k, jpeg->last, zeros);
        if (k <= jpeg->last && found != 0) {
            block->value[k] = found;
            block->last = k > block->last ? k : block->last;
        }
        k++;
    }
    if (jpeg->end_of_band > 0u) {
        jpeg->end_of_band--;
        (void)refine_values(jpeg, &bits, k, block->last < jpeg->last ? block->last : jpeg->last, 64);
    }
    return end_block(jpeg, bits, symbol >= 0);
}

/* Rewrite the first `blocks` blocks of a stream in a format that holds less. */
static CoefWriter rewrite(Jpeg *jpeg, const Component *c, uint16_t stream, uint32_t blocks) {
    CoefReader reader = CoefReader_Open(&jpeg->store, stream);
    CoefWriter writer = CoefWriter_Open(&jpeg->store, true);
    CoefBlock *block = &jpeg->spare;
    for (uint32_t i = 0u; i < blocks; ++i) {
        bool inside = is_inside(c, i % c->blocks_x, i / c->blocks_x);
        CoefReader_Next(&reader, &jpeg->before, inside, block);
        (void)CoefWriter_Next(&writer, &jpeg->after, inside, block);
        CoefBlock_Clear(block);
    }
    CoefReader_Close(&reader);
    return writer;
}

/* The store is full. First give up on refining the coefficients, which is
 * hardly visible; then halve the resolution of one component after another.
 * `current` is the one being written, `blocks` blocks of it so far. */
static void save_memory(Jpeg *jpeg, Component *current, CoefWriter *writer, uint32_t blocks) {
    bool refine = false;
    for (int i = 0; i < jpeg->components; ++i) {
        refine |= jpeg->component[i].refine;
    }
    Component *coarser = refine ? NULL : finest(jpeg, LEVEL_ONE_PIXEL);
    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        if (!refine && c != coarser) {
            continue;
        }
        describe(c, &jpeg->before);
        c->refine = false;
        if (c == coarser) {
            set_level(c, c->level + 1);
        }
        describe(c, &jpeg->after);
        if (c == current) {
            uint16_t stream = CoefWriter_Close(writer);
            *writer = rewrite(jpeg, c, stream, c->n > 1 ? blocks : 0u);
            writer->shrinking = false;
            jpeg->to = jpeg->after;
        } else {
            CoefWriter other = rewrite(jpeg, c, c->stream, c->n > 1 ? c->blocks_x * c->blocks_y : 0u);
            c->stream = CoefWriter_Close(&other);
        }
    }
}

static void read_ac_scan(Jpeg *jpeg, Component *c) {
    const Huffman *table = &jpeg->ac_table[c->ac_id];
    CoefBlock *block = &jpeg->coefs;
    bool damaged = false;

    describe(c, &jpeg->from);
    for (int k = jpeg->first; k <= jpeg->last; ++k) {
        c->shift[k] = (uint8_t)jpeg->low;
    }
    describe(c, &jpeg->to);
    CoefReader reader = CoefReader_Open(&jpeg->store, c->stream);
    CoefWriter writer = CoefWriter_Open(&jpeg->store, false);
    c->stream = COEF_NONE;

    /* Every block has to be copied, even if the scan ends early. */
    uint32_t blocks = 0u;
    for (uint32_t by = 0u; by < c->blocks_y && ImageInput_KeepGoing(jpeg->in); ++by) {
        for (uint32_t bx = 0u; bx < c->blocks_x; ++bx, ++blocks) {
            bool inside = is_inside(c, bx, by);
            CoefReader_Next(&reader, &jpeg->from, inside, block);
            count_mcu(jpeg);
            if (!jpeg->lost) {
                damaged |= !(jpeg->high > 0 ? refine_ac(jpeg, table) : read_first_ac(jpeg, table));
            }
            while (c->n > 1 && !CoefWriter_Next(&writer, &jpeg->to, inside, block)) {
                save_memory(jpeg, c, &writer, blocks);
            }
            CoefBlock_Clear(block);
        }
    }
    CoefReader_Close(&reader);
    c->stream = CoefWriter_Close(&writer);
    c->refine &= !damaged; /* what is zero now may not be in the encoder's view */
}

/* Whether an AC scan holds anything for this component that can be used. */
static bool wants_ac_scan(const Jpeg *jpeg, Component *c) {
    if (c->n == 1 || (jpeg->high > 0 && !c->refine)) {
        return false;
    }
    bool wanted = c->refine && jpeg->low > 0; /* later scans depend on it */
    for (int k = jpeg->first; k <= jpeg->last; ++k) {
        if (c->shift[k] != (jpeg->high > 0 ? (uint32_t)jpeg->high : UNSEEN)) {
            return false; /* out of order */
        }
        wanted |= (natural[k] & 7) < c->n && (natural[k] >> 3) < c->n;
    }
    for (int k = jpeg->first; k <= jpeg->last && !wanted; ++k) {
        c->shift[k] = (uint8_t)jpeg->low; /* finished with these */
    }
    return wanted;
}

/* --- Drawing what was kept -------------------------------------------- */

/* Make samples for the next row of units of a component. */
static void make_dc_row(Component *c) {
    const uint32_t row = c->ready - c->unit_y, side = 1u << c->merge;
    const uint32_t rows = c->blocks_y - (c->ready << c->merge);
    for (uint32_t x = 0u; x < c->units_x; ++x) {
        /* The last units may have fewer blocks in them. */
        uint32_t columns = c->blocks_x - ((c->unit_x + x) << c->merge);
        int32_t blocks = (int32_t)((columns < side ? columns : side) * (rows < side ? rows : side));
        uint32_t sum = (uint32_t)(get_dc(c, (size_t)row * c->units_x + x) * (int32_t)c->quant[0]);
        int32_t value = (int32_t)(sum + (uint32_t)(blocks * (8 * 128 + 4))) / (blocks * 8);
        c->samples[x] = (uint8_t)(value < 0 ? 0 : value > 255 ? 255 : value);
    }
}

static void make_block_row(Jpeg *jpeg, Component *c) {
    const uint32_t by = c->ready / (uint32_t)c->n;
    CoefBlock *coefs = &jpeg->coefs;
    describe(c, &jpeg->from);
    for (uint32_t bx = 0u; bx < c->blocks_x; ++bx) {
        bool inside = is_inside(c, bx, by);
        CoefReader_Next(&c->reader, &jpeg->from, inside, coefs);
        if (inside) {
            size_t index = (size_t)(by - c->unit_y) * c->units_x + bx - c->unit_x;
            clear_block(jpeg->block, c->n);
            jpeg->block[0] = get_dc(c, index) * (int32_t)c->quant[0];
            for (int k = 1; k <= coefs->last; ++k) {
                int32_t value = coefs->value[k];
                if (value != 0 && jpeg->from.use[1][k] == COEF_KEEP) {
                    /* The middle of what it can be if low bits are missing. */
                    int32_t half = (1 << jpeg->from.shift[k]) >> 1;
                    value += value > 0 ? half : -half;
                    jpeg->block[natural[k]] = (int32_t)((uint32_t)value * c->quant[k]);
                }
            }
            make_samples(jpeg, c, block_samples(c, bx, by), coefs->last);
        }
        CoefBlock_Clear(coefs);
    }
}

static void draw_kept(Jpeg *jpeg) {
    for (int i = 0; i < jpeg->components; ++i) {
        Component *c = &jpeg->component[i];
        c->reader = CoefReader_Open(&jpeg->store, c->stream);
        if (c->dc && c->n > 1) {
            describe(c, &jpeg->from);
            for (uint32_t left = c->unit_y * c->blocks_x; left > 0u; --left) {
                CoefReader_Next(&c->reader, &jpeg->from, false, &jpeg->coefs);
                CoefBlock_Clear(&jpeg->coefs);
            }
        }
    }
    ImageCanvas *canvas = &jpeg->canvas;
    while (!ImageCanvas_IsDone(canvas) && ImageInput_KeepGoing(jpeg->in)) {
        for (int i = 0; i < jpeg->components; ++i) {
            Component *c = &jpeg->component[i];
            while (!ImageScaler_Advance(&canvas->plane[i], canvas->size, c->ready)) {
                if (c->n == 1) {
                    make_dc_row(c);
                } else {
                    make_block_row(jpeg, c);
                }
                c->ready += (uint32_t)c->n;
            }
        }
        ImageCanvas_WriteRow(canvas);
    }
}

/* --- Headers ---------------------------------------------------------- */

/* The next byte of the marker segment, or -1 at its end. */
static int segment_byte(Jpeg *jpeg) {
    if (jpeg->segment_left == 0u) {
        return -1;
    }
    jpeg->segment_left--;
    return ImageInput_Byte(jpeg->in);
}

static bool segment_read(Jpeg *jpeg, uint8_t *out, uint32_t bytes) {
    if (bytes > jpeg->segment_left) {
        return false;
    }
    jpeg->segment_left -= bytes;
    return ImageInput_Read(jpeg->in, out, bytes);
}

static bool read_quant(Jpeg *jpeg) {
    while (jpeg->segment_left > 0u) {
        int head = segment_byte(jpeg);
        uint32_t wide = (uint32_t)head >> 4, id = (uint32_t)head & 15u;
        uint8_t data[2];
        if (head < 0 || wide > 1u || id > 3u) {
            return false;
        }
        for (int k = 0; k < 64; ++k) {
            if (!segment_read(jpeg, data + 1u - wide, 1u + wide)) {
                return false;
            }
            jpeg->quant[id][k] = (uint16_t)(wide ? data[0] << 8 | data[1] : data[1]);
        }
        jpeg->quant_defined[id] = true;
    }
    return true;
}

static bool read_huffman(Jpeg *jpeg) {
    while (jpeg->segment_left > 0u) {
        uint8_t head[17];
        if (!segment_read(jpeg, head, sizeof(head)) || (head[0] & 0xEFu) > 3u) {
            return false;
        }
        Huffman *table = &(head[0] >> 4 ? jpeg->ac_table : jpeg->dc_table)[head[0] & 3u];
        uint32_t count = 0u;
        for (int i = 1; i <= 16; ++i) {
            count += head[i];
        }
        table->defined = false;
        if (count > sizeof(table->symbols) || !segment_read(jpeg, table->symbols, count) ||
            !build_huffman(table, head + 1)) {
            return false;
        }
    }
    return true;
}

static ImageResult read_frame(Jpeg *jpeg, int marker) {
    uint8_t data[6];
    if (jpeg->components > 0 || !segment_read(jpeg, data, 6u)) {
        return IMAGE_CORRUPT;
    }
    jpeg->progressive = marker == 0xC2;
    jpeg->height = (uint32_t)data[1] << 8 | data[2];
    jpeg->width = (uint32_t)data[3] << 8 | data[4];
    if (jpeg->width == 0u) {
        return IMAGE_CORRUPT;
    }
    /* A height of 0 is legal: it comes after the first scan. Nobody does that. */
    if (data[0] != 8u || jpeg->height == 0u ||
        (data[5] != 1u && data[5] != 3u && data[5] != 4u)) {
        return IMAGE_UNSUPPORTED;
    }
    for (int i = 0; i < data[5]; ++i) {
        Component *c = &jpeg->component[i];
        uint8_t about[3];
        if (!segment_read(jpeg, about, 3u)) {
            return IMAGE_CORRUPT;
        }
        c->id = about[0];
        c->h = about[1] >> 4;
        c->v = about[1] & 15u;
        c->quant_id = about[2];
        if (c->h < 1u || c->h > 4u || c->v < 1u || c->v > 4u || c->quant_id > 3u) {
            return IMAGE_CORRUPT;
        }
        jpeg->h_max = c->h > jpeg->h_max ? c->h : jpeg->h_max;
        jpeg->v_max = c->v > jpeg->v_max ? c->v : jpeg->v_max;
    }
    jpeg->components = data[5];
    return IMAGE_OK;
}

static bool read_scan_header(Jpeg *jpeg) {
    uint8_t data[3];
    int count = segment_byte(jpeg);
    if (count < 1 || count > jpeg->components) {
        return false;
    }
    jpeg->scan_components = count;
    for (int i = 0; i < count; ++i) {
        if (!segment_read(jpeg, data, 2u)) {
            return false;
        }
        Component *found = NULL;
        for (int j = 0; j < jpeg->components && !found; ++j) {
            Component *c = &jpeg->component[j];
            bool used = false; /* identifiers are not always unique */
            for (int k = 0; k < i; ++k) {
                used |= jpeg->scan[k] == c;
            }
            found = (c->id == data[0] && !used) ? c : NULL;
        }
        if (!found || (data[1] & 0xCCu) != 0u) {
            return false;
        }
        found->dc_id = data[1] >> 4;
        found->ac_id = data[1] & 3u;
        jpeg->scan[i] = found;
    }
    if (!segment_read(jpeg, data, 3u)) {
        return false;
    }
    jpeg->first = data[0];
    jpeg->last = data[1];
    jpeg->high = data[2] >> 4;
    jpeg->low = data[2] & 15u;
    if (!jpeg->progressive) {
        return true; /* these are fixed, and not always filled in */
    }
    return jpeg->low <= 13 && (jpeg->high == 0 || jpeg->high == jpeg->low + 1) &&
           (jpeg->first == 0 ? jpeg->last == 0
                             : jpeg->last >= jpeg->first && jpeg->last <= 63 && count == 1);
}

/* Whether the tables that the scan names are there. */
static bool has_tables(const Jpeg *jpeg) {
    for (int i = 0; i < jpeg->scan_components; ++i) {
        const Component *c = jpeg->scan[i];
        bool dc = !jpeg->progressive || (jpeg->first == 0 && jpeg->high == 0);
        bool ac = !jpeg->progressive || jpeg->first > 0;
        if ((dc && !jpeg->dc_table[c->dc_id].defined) || (ac && !jpeg->ac_table[c->ac_id].defined) ||
            (!c->seen && !jpeg->quant_defined[c->quant_id])) {
            return false;
        }
    }
    return true;
}

/* DC scans add up, so one that comes twice would do harm. */
static bool wants_dc_scan(Jpeg *jpeg) {
    for (int i = 0; i < jpeg->scan_components; ++i) {
        uint8_t shift = jpeg->scan[i]->shift[0];
        if (jpeg->progressive ? shift != (jpeg->high > 0 ? jpeg->high : (int)UNSEEN) : shift != UNSEEN) {
            return false;
        }
    }
    for (int i = 0; i < jpeg->scan_components; ++i) {
        jpeg->scan[i]->shift[0] = (uint8_t)(jpeg->progressive ? jpeg->low : 0);
    }
    return true;
}

/* Read one scan. IMAGE_OK unless it is pointless to go on. */
static ImageResult read_scan(Jpeg *jpeg) {
    if (!read_scan_header(jpeg) || !has_tables(jpeg)) {
        return IMAGE_CORRUPT;
    }
    if (!ImageInput_Skip(jpeg->in, jpeg->segment_left)) {
        return IMAGE_CORRUPT;
    }
    jpeg->segment_left = 0u;

    bool complete = !jpeg->progressive && jpeg->scan_components == jpeg->components;
    if (!jpeg->planned) {
        ImageResult result = make_plan(jpeg, jpeg->progressive ? KEEP_COEFFICIENTS
                                           : complete          ? DRAW_AT_ONCE
                                                               : KEEP_SAMPLES);
        if (result != IMAGE_OK) {
            return result;
        }
    } else {
        complete = false;
    }
    for (int i = 0; i < jpeg->scan_components; ++i) {
        Component *c = jpeg->scan[i];
        if (!c->seen) { /* the table may change after the scan */
            memcpy(c->quant, jpeg->quant[c->quant_id], sizeof(c->quant));
            c->seen = true;
        }
    }

    jpeg->over = false;
    begin_segment(jpeg);
    if (complete) {
        if (!open_canvas(jpeg)) {
            return IMAGE_TOO_LARGE;
        }
        read_mcus(jpeg, read_sequential_block, true);
        jpeg->drawn = true;
    } else if (jpeg->progressive && jpeg->first > 0) {
        if (wants_ac_scan(jpeg, jpeg->scan[0])) {
            read_ac_scan(jpeg, jpeg->scan[0]);
        }
    } else if (wants_dc_scan(jpeg)) {
        read_mcus(jpeg, jpeg->progressive ? read_dc_block : read_sequential_block, false);
    }
    return IMAGE_OK;
}

static bool all_seen(const Jpeg *jpeg) {
    for (int i = 0; i < jpeg->components; ++i) {
        if (!jpeg->component[i].seen) {
            return false;
        }
    }
    return true;
}

/* Read everything up to the end of the picture. */
static ImageResult read_segments(Jpeg *jpeg) {
    while (!jpeg->drawn && (jpeg->progressive || jpeg->components == 0 || !all_seen(jpeg))) {
        int marker = find_marker(jpeg);
        if (marker == MARKER_EOI) {
            return IMAGE_OK;
        }
        if (marker < 0xC0 || (marker >= 0xD0 && marker <= 0xD8)) {
            continue; /* stands alone */
        }
        uint8_t length[2];
        if (!ImageInput_Read(jpeg->in, length, 2u)) {
            return IMAGE_OK;
        }
        jpeg->segment_left = (uint32_t)length[0] << 8 | length[1];
        if (jpeg->segment_left < 2u) {
            return IMAGE_CORRUPT;
        }
        jpeg->segment_left -= 2u;

        ImageResult result = IMAGE_OK;
        uint8_t data[12];
        switch (marker) {
            case 0xC0:
            case 0xC1:
            case 0xC2:
                result = read_frame(jpeg, marker);
                break;
            case 0xC4:
                result = read_huffman(jpeg) ? IMAGE_OK : IMAGE_CORRUPT;
                break;
            case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC8: case 0xC9: case 0xCA:
            case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
                return IMAGE_UNSUPPORTED; /* lossless, hierarchical or arithmetic coding */
            case 0xDA:
                result = read_scan(jpeg);
                break;
            case 0xDB:
                result = read_quant(jpeg) ? IMAGE_OK : IMAGE_CORRUPT;
                break;
            case 0xDD:
                if (!segment_read(jpeg, data, 2u)) {
                    return IMAGE_CORRUPT;
                }
                jpeg->restart_interval = (uint32_t)data[0] << 8 | data[1];
                break;
            case 0xE0:
                jpeg->jfif |= segment_read(jpeg, data, 5u) && memcmp(data, "JFIF", 5u) == 0;
                break;
            case 0xEE:
                if (segment_read(jpeg, data, 12u) && memcmp(data, "Adobe", 5u) == 0) {
                    jpeg->adobe = data[11];
                }
                break;
            default:
                break;
        }
        if (result != IMAGE_OK) {
            return result;
        }
        (void)ImageInput_Skip(jpeg->in, jpeg->segment_left);
    }
    return IMAGE_OK;
}

ImageResult ImageJpeg_Decode(ImageInput *in, ImageWork *work, uint16_t *out, int size) {
    Jpeg *jpeg = ImageWork_Take(work, sizeof(*jpeg));
    if (!jpeg) {
        return IMAGE_TOO_LARGE;
    }
    jpeg->in = in;
    jpeg->work = work;
    jpeg->canvas.out = out;
    jpeg->canvas.size = size;
    jpeg->adobe = -1;

    ImageResult result = read_segments(jpeg);
    if (jpeg->good_blocks == 0u) {
        return result == IMAGE_OK ? IMAGE_CORRUPT : result;
    }
    /* Show what there is, even if the file broke off in the middle. */
    if (!jpeg->drawn) {
        if (!open_canvas(jpeg)) {
            return IMAGE_TOO_LARGE;
        }
        draw_kept(jpeg);
    }
    return IMAGE_OK;
}
