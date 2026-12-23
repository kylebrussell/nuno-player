#include "image_private.h"

/* Samples between the stages are 8.8 fixed point, so white is 0xFF00. */
#define WHITE 0xFF00
#define HALF  0x8000

#define NO_ROW UINT32_MAX

/* --- Where the samples come from -------------------------------------- */

void ImageAxis_Init(ImageAxis *axis, uint32_t side, uint32_t crop, int size,
                    uint32_t num, uint32_t den) {
    axis->start = (uint64_t)(side - crop) * (uint32_t)size * num;
    axis->step = (uint64_t)crop * 2u * num;
    axis->divisor = (uint64_t)(uint32_t)size * 2u * den;
    axis->limit = (side * num + den - 1u) / den;
    axis->smooth = axis->step < axis->divisor;
    if (!axis->smooth) {
        /* Rounded down, so that the last weight never has to be negative. */
        uint64_t width = (axis->step << 16) / axis->divisor + 1u;
        axis->inner_weight = (uint16_t)(((uint64_t)IMAGE_WEIGHT_ONE << 16) / width);
    }
}

ImageSpan ImageAxis_Span(const ImageAxis *axis, int index) {
    /* The edges of the output sample, in 1/65536 of a source sample. */
    uint64_t from = ((axis->start + axis->step * (uint32_t)index) << 16) / axis->divisor;
    uint64_t to = ((axis->start + axis->step * ((uint32_t)index + 1u)) << 16) / axis->divisor;
    uint32_t end = axis->limit - 1u;
    uint32_t first, last, weight;

    if (axis->smooth) {
        uint64_t centre = (from + to) / 2u;
        centre = centre > 0x8000u ? centre - 0x8000u : 0u;
        first = (uint32_t)(centre >> 16);
        last = first + 1u;
        weight = IMAGE_WEIGHT_ONE - (((uint32_t)centre & 0xFFFFu) >> (16 - IMAGE_WEIGHT_BITS));
    } else {
        first = (uint32_t)(from >> 16);
        last = (uint32_t)((to - 1u) >> 16);
        weight = (uint32_t)(((0x10000u - (from & 0xFFFFu)) << IMAGE_WEIGHT_BITS) / (to - from));
    }
    if (last > end) {
        last = end;
    }
    if (first >= last || weight == IMAGE_WEIGHT_ONE) {
        first = first < last ? first : last;
        return (ImageSpan){ (uint16_t)first, (uint16_t)first, IMAGE_WEIGHT_ONE, 0u };
    }
    uint32_t inner = (last - first - 1u) * axis->inner_weight;
    return (ImageSpan){ (uint16_t)first, (uint16_t)last, (uint16_t)weight,
                        (uint16_t)(IMAGE_WEIGHT_ONE - weight - inner) };
}

/* --- One plane -------------------------------------------------------- */

void ImageScaler_SetRows(ImageScaler *scaler, int size, const uint8_t *rows, size_t stride,
                         int pixel_stride, uint32_t first_column, uint32_t first_row,
                         uint32_t ring_rows) {
    scaler->rows = rows;
    scaler->stride = stride;
    scaler->pixel_stride = pixel_stride;
    scaler->first_row = first_row;
    scaler->ring_rows = ring_rows;
    for (int i = 0; i < size; ++i) {
        ImageSpan span = ImageAxis_Span(&scaler->across, i);
        span.first = (uint16_t)(span.first - first_column);
        span.last = (uint16_t)(span.last - first_column);
        scaler->spans[i] = span;
    }
}

static void scale_across(const ImageScaler *scaler, int size, const uint8_t *samples, uint16_t *out) {
    const int stride = scaler->pixel_stride;
    const uint32_t inner_weight = scaler->across.inner_weight;
    for (int i = 0; i < size; ++i) {
        const ImageSpan *span = &scaler->spans[i];
        const uint8_t *sample = samples + (size_t)span->first * (size_t)stride;
        uint32_t sum = (uint32_t)*sample * span->first_weight;
        int count = span->last - span->first;
        if (count > 0) {
            uint32_t inner = 0u;
            for (; count > 1; --count) {
                sample += stride;
                inner += *sample;
            }
            sum += inner * inner_weight + (uint32_t)sample[stride] * span->last_weight;
        }
        out[i] = (uint16_t)(sum >> (IMAGE_WEIGHT_BITS - 8));
    }
}

/* Neighbouring output rows often share a source row, so keep the last two. */
static const uint16_t *scaled_line(ImageScaler *scaler, int size, uint32_t row) {
    uint16_t *line = scaler->line[row & 1u];
    if (scaler->line_row[row & 1u] != row) {
        uint32_t stored = (row - scaler->first_row) % scaler->ring_rows;
        scale_across(scaler, size, scaler->rows + stored * scaler->stride, line);
        scaler->line_row[row & 1u] = row;
    }
    return line;
}

static void begin_row(ImageScaler *scaler, int index) {
    scaler->span = ImageAxis_Span(&scaler->down, index);
    scaler->row = scaler->span.first;
}

bool ImageScaler_Advance(ImageScaler *scaler, int size, uint32_t available) {
    const ImageSpan *span = &scaler->span;
    for (; scaler->row <= span->last; ++scaler->row) {
        if (scaler->row >= available) {
            return false;
        }
        const uint16_t *line = scaled_line(scaler, size, scaler->row);
        uint32_t *sum = scaler->sum;
        if (scaler->row == span->first) {
            for (int i = 0; i < size; ++i) {
                sum[i] = (uint32_t)line[i] * span->first_weight;
            }
            continue;
        }
        uint32_t weight = scaler->row == span->last ? span->last_weight : scaler->down.inner_weight;
        for (int i = 0; i < size; ++i) {
            sum[i] += line[i] * weight;
        }
    }
    return true;
}

/* --- Colour ----------------------------------------------------------- */

static int32_t clamp(int32_t value) {
    return value < 0 ? 0 : value > WHITE ? WHITE : value;
}

static void ycc_to_rgb(const int32_t in[3], int32_t rgb[3]) {
    int32_t y = in[0], cb = in[1] - HALF, cr = in[2] - HALF;
    rgb[0] = clamp(y + ((cr * 22970) >> 14));              /* 1.402 */
    rgb[1] = clamp(y - ((cb * 5638 + cr * 11700) >> 14));  /* 0.344, 0.714 */
    rgb[2] = clamp(y + ((cb * 29032) >> 14));              /* 1.772 */
}

static void to_rgb(ImageColour colour, int32_t in[4], int32_t rgb[3]) {
    switch (colour) {
        case IMAGE_GREY:
            rgb[0] = rgb[1] = rgb[2] = in[0];
            return;
        case IMAGE_YCC:
            ycc_to_rgb(in, rgb);
            return;
        case IMAGE_YCCK:
            ycc_to_rgb(in, rgb);
            in[0] = WHITE - rgb[0];
            in[1] = WHITE - rgb[1];
            in[2] = WHITE - rgb[2];
            break;
        case IMAGE_CMYK_INVERTED:
            for (int i = 0; i < 4; ++i) {
                in[i] = WHITE - in[i];
            }
            break;
        case IMAGE_CMYK:
            break;
        default:
            rgb[0] = in[0];
            rgb[1] = in[1];
            rgb[2] = in[2];
            return;
    }
    for (int i = 0; i < 3; ++i) {
        rgb[i] = (int32_t)((uint32_t)in[i] * (uint32_t)in[3] / (uint32_t)WHITE);
    }
}

/* Ordered dither: the threshold stays below one step, so black and white, which
 * need no rounding, are left alone. */
static uint16_t to_565(const int32_t rgb[3], int x, int y) {
    static const uint8_t bayer[4][4] = {
        { 0, 8, 2, 10 }, { 12, 4, 14, 6 }, { 3, 11, 1, 9 }, { 15, 7, 13, 5 },
    };
    uint32_t threshold = (2u * bayer[y & 3][x & 3] + 1u) * (WHITE / 32u);
    uint32_t r = ((uint32_t)rgb[0] * 31u + threshold) / (uint32_t)WHITE;
    uint32_t g = ((uint32_t)rgb[1] * 63u + threshold) / (uint32_t)WHITE;
    uint32_t b = ((uint32_t)rgb[2] * 31u + threshold) / (uint32_t)WHITE;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

/* --- The output picture ----------------------------------------------- */

bool ImageCanvas_Init(ImageCanvas *canvas, ImageWork *work, int planes, ImageColour colour,
                      uint16_t *out, int size) {
    canvas->planes = planes;
    canvas->colour = colour;
    canvas->out = out;
    canvas->size = size;
    canvas->row = 0;
    for (int p = 0; p < planes; ++p) {
        ImageScaler *scaler = &canvas->plane[p];
        size_t count = (size_t)size;
        scaler->spans = ImageWork_Take(work, count * sizeof(*scaler->spans));
        scaler->sum = ImageWork_Take(work, count * sizeof(*scaler->sum));
        scaler->line[0] = ImageWork_Take(work, count * sizeof(*scaler->line[0]));
        scaler->line[1] = ImageWork_Take(work, count * sizeof(*scaler->line[1]));
        if (!scaler->spans || !scaler->sum || !scaler->line[0] || !scaler->line[1]) {
            return false;
        }
        scaler->line_row[0] = scaler->line_row[1] = NO_ROW;
        begin_row(scaler, 0);
    }
    return true;
}

void ImageCanvas_WriteRow(ImageCanvas *canvas) {
    const int size = canvas->size, y = canvas->row;
    uint16_t *out = canvas->out + (size_t)y * (size_t)size;
    for (int x = 0; x < size; ++x) {
        int32_t in[IMAGE_MAX_PLANES], rgb[3];
        for (int p = 0; p < canvas->planes; ++p) {
            in[p] = (int32_t)(canvas->plane[p].sum[x] >> IMAGE_WEIGHT_BITS);
        }
        to_rgb(canvas->colour, in, rgb);
        out[x] = to_565(rgb, x, y);
    }
    canvas->row = y + 1;
    if (canvas->row < size) {
        for (int p = 0; p < canvas->planes; ++p) {
            begin_row(&canvas->plane[p], canvas->row);
        }
    }
}
