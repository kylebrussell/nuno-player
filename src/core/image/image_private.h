#ifndef NUNO_IMAGE_PRIVATE_H
#define NUNO_IMAGE_PRIVATE_H

#include "nuno/image.h"

/* Everything here treats the file as hostile: sizes are checked where they are
 * read, and arithmetic on decoded values is either bounded or unsigned. */

/* --- Input ------------------------------------------------------------ */

#define IMAGE_INPUT_BYTES 4096u

typedef struct {
    const ImageSource *source;
    uint8_t *buffer;
    const uint8_t *next;
    const uint8_t *end;
    bool finished; /* nothing more to read, or told to stop */
    bool stopped;
} ImageInput;

/* Reads the next buffer and returns its first byte, or -1 at the end. */
int ImageInput_Refill(ImageInput *in);

static inline int ImageInput_Byte(ImageInput *in) {
    return in->next < in->end ? *in->next++ : ImageInput_Refill(in);
}

bool ImageInput_Read(ImageInput *in, uint8_t *out, size_t bytes);
bool ImageInput_Skip(ImageInput *in, size_t bytes);

/* For long stretches of work without reading. False once told to stop. */
bool ImageInput_KeepGoing(ImageInput *in);

/* --- Work memory ------------------------------------------------------ */

typedef struct {
    uint8_t *next;
    size_t left;
} ImageWork;

/* Zeroed and 8-byte aligned; NULL if it does not fit. */
void *ImageWork_Take(ImageWork *work, size_t bytes);

/* --- Scaling and colour ----------------------------------------------- */

#define IMAGE_MAX_PLANES 4
#define IMAGE_MAX_SIZE 2048 /* of the output; keeps the arithmetic in range */
#define IMAGE_MAX_SIDE 65535u

/* The source samples that make up one output sample. The weights of all of
 * them, `inner` for those between the two ends, add up to IMAGE_WEIGHT_ONE. */
#define IMAGE_WEIGHT_BITS 15
#define IMAGE_WEIGHT_ONE (1u << IMAGE_WEIGHT_BITS)

typedef struct {
    uint16_t first;
    uint16_t last;
    uint16_t first_weight;
    uint16_t last_weight;
} ImageSpan;

/* Maps output samples onto one direction of a plane that holds the picture at
 * `num / den` of its real size. */
typedef struct {
    uint64_t start; /* these three are scaled by `divisor` */
    uint64_t step;
    uint64_t divisor;
    uint32_t limit; /* samples in the plane */
    uint16_t inner_weight;
    bool smooth;    /* enlarging: interpolate instead of averaging */
} ImageAxis;

void ImageAxis_Init(ImageAxis *axis, uint32_t side, uint32_t crop, int size,
                    uint32_t num, uint32_t den);
ImageSpan ImageAxis_Span(const ImageAxis *axis, int index);

/* Scales one plane. Rows come from a ring of `ring_rows`, in which row
 * `first_row` of the plane is the first one. */
typedef struct {
    const uint8_t *rows;
    size_t stride;
    uint32_t first_row;
    uint32_t ring_rows;
    int pixel_stride;

    ImageAxis across;
    ImageAxis down;
    ImageSpan *spans;  /* across, relative to the start of a stored row */
    uint16_t *line[2]; /* rows scaled across, the odd and the even ones */
    uint32_t line_row[2];
    uint32_t *sum;
    ImageSpan span;    /* down, for the output row being made */
    uint32_t row;      /* next one to add to it */
} ImageScaler;

typedef enum {
    IMAGE_GREY,
    IMAGE_RGB,
    IMAGE_YCC,
    IMAGE_CMYK,          /* 255 is no ink: what Adobe programs write */
    IMAGE_CMYK_INVERTED, /* 255 is full ink */
    IMAGE_YCCK,          /* as Adobe programs write it */
} ImageColour;

/* The output picture, made from top to bottom out of one or more planes. */
typedef struct {
    ImageScaler plane[IMAGE_MAX_PLANES];
    int planes;
    ImageColour colour;
    uint16_t *out;
    int size;
    int row;
} ImageCanvas;

/* Set `across` and `down` of every plane first. */
bool ImageCanvas_Init(ImageCanvas *canvas, ImageWork *work, int planes, ImageColour colour,
                      uint16_t *out, int size);

/* Tell where the samples of a plane are. `first_column` is the one stored first. */
void ImageScaler_SetRows(ImageScaler *scaler, int size, const uint8_t *rows, size_t stride,
                         int pixel_stride, uint32_t first_column, uint32_t first_row,
                         uint32_t ring_rows);

/* Take in what the next output row needs from the rows before `available`.
 * True when that is everything. */
bool ImageScaler_Advance(ImageScaler *scaler, int size, uint32_t available);

/* Write the next output row, once all planes have what it needs. */
void ImageCanvas_WriteRow(ImageCanvas *canvas);

static inline bool ImageCanvas_IsDone(const ImageCanvas *canvas) {
    return canvas->row >= canvas->size;
}

/* --- Formats ---------------------------------------------------------- */

/* Both start right after the bytes that identify the format. */
ImageResult ImageJpeg_Decode(ImageInput *in, ImageWork *work, uint16_t *out, int size);
ImageResult ImagePng_Decode(ImageInput *in, ImageWork *work, uint16_t *out, int size);

/* --- JPEG helpers ----------------------------------------------------- */

/* Inverse DCT of a block of dequantised coefficients in natural order, reduced
 * to n x n pixels; n is 1, 2, 4 or 8. Only the first n rows and columns count. */
void ImageJpeg_InverseDct(const int32_t block[64], int n, uint8_t *out, size_t stride);

/*
 * The AC coefficients of a progressive JPEG arrive in several passes over the
 * picture, always in the same block order. So they are kept as one compressed
 * stream per component, which every pass reads and writes anew: a typical block
 * takes four to eight bytes instead of 126. Streams are chains of small chunks,
 * and reading frees them for writing.
 */
#define COEF_CHUNK_WORDS 128 /* the first one links to the next chunk */
#define COEF_NONE 0xFFFFu

typedef struct {
    uint16_t (*chunks)[COEF_CHUNK_WORDS];
    uint16_t free;       /* first of the free chunks */
    uint16_t free_count;
} CoefStore;

typedef enum {
    COEF_DROP,
    COEF_MARK, /* only that it is not zero, which later passes depend on */
    COEF_KEEP,
} CoefUse;

/* What a stream holds, by position in zigzag order. */
typedef struct {
    uint8_t use[2][64]; /* a CoefUse for blocks outside [0] and inside [1] the shown part */
    uint8_t shift[64];  /* low bits that have not arrived yet */
} CoefFormat;

typedef struct {
    int32_t value[64]; /* zigzag order; all zero after `last` */
    int last;
} CoefBlock;

typedef struct {
    CoefStore *store;
    uint16_t chunk;
    uint16_t at;
    uint32_t window;
    int bits;
} CoefReader;

typedef struct {
    CoefStore *store;
    uint16_t head;
    uint16_t chunk;
    uint16_t at;
    uint32_t window;
    int bits;
    bool shrinking; /* may use the last few chunks */
    bool full;
} CoefWriter;

void CoefStore_Init(CoefStore *store, void *memory, size_t bytes);

CoefReader CoefReader_Open(CoefStore *store, uint16_t stream);
/* `block` has to be clear. Blocks past the end of the stream are empty. */
void CoefReader_Next(CoefReader *reader, const CoefFormat *format, bool inside, CoefBlock *block);
void CoefReader_Close(CoefReader *reader);

CoefWriter CoefWriter_Open(CoefStore *store, bool shrinking);
/* False, and nothing written, if the store is full. */
bool CoefWriter_Next(CoefWriter *writer, const CoefFormat *format, bool inside, const CoefBlock *block);
uint16_t CoefWriter_Close(CoefWriter *writer); /* returns the stream */

void CoefBlock_Clear(CoefBlock *block);

#endif /* NUNO_IMAGE_PRIVATE_H */
