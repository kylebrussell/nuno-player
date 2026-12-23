#ifndef NUNO_IMAGE_H
#define NUNO_IMAGE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Decodes album art, JPEG or PNG, straight to a small square RGB565 picture.
 *
 * JPEG: baseline, extended and progressive Huffman coding with 8-bit samples;
 * grey, YCbCr, RGB, CMYK and YCCK; any sampling factors; restart intervals.
 * PNG: every colour type and bit depth, with transparency shown over white.
 * Not supported: arithmetic-coded, lossless, hierarchical and 12-bit JPEG, and
 * interlaced PNG. Colour profiles, gamma and EXIF rotation are ignored.
 */

/* Sequential reads; returns fewer bytes than asked only at the end or on error. */
typedef size_t (*ImageRead)(void *context, void *out, size_t bytes);

/* Polled now and then; false abandons the decode. May be NULL. */
typedef bool (*ImageContinue)(void *context);

typedef struct {
    ImageRead read;
    ImageContinue keep_going;
    void *context;
    void *work;          /* scratch memory, 8-byte aligned; nothing is allocated */
    size_t work_bytes;
} ImageSource;

typedef enum {
    IMAGE_OK,          /* also for a damaged or cut off file of which some could be shown */
    IMAGE_STOPPED,     /* keep_going said so */
    IMAGE_UNSUPPORTED,
    IMAGE_CORRUPT,     /* or not a picture at all */
    IMAGE_TOO_LARGE,   /* for the work memory */
} ImageResult;

/*
 * Enough for sizes up to 240 and
 *   baseline JPEG in one scan (nearly all are) of any size, 65535 x 65535;
 *   progressive JPEG, or baseline with a scan per component, up to about
 *   11000 x 11000 with 4:2:0 and 7800 x 7800 with 4:4:4 sampling;
 *   PNG up to 30000 pixels wide in any format, or 56000 in 8-bit RGB.
 * Beyond that the result is IMAGE_TOO_LARGE.
 *
 * Progressive JPEG has to be kept until its last scan. It stays as sharp as
 * baseline up to about 1600 x 1600 with 4:2:0 sampling. When there is no more
 * room, first the last bits of precision go and then resolution, chroma before
 * luma, down to one pixel for a block of 8 x 8 or more.
 *
 * With 96 KB, PNG and baseline JPEG in one scan still work up to 4000 x 4000.
 */
#define IMAGE_WORK_BYTES (384u * 1024u)

/* Decode a JPEG or PNG (told apart by its first bytes) and scale it to exactly
 * size x size RGB565 pixels, cropping the longer side equally at both ends.
 * Unless the result is IMAGE_OK, `out` may have been partly written. */
ImageResult Image_DecodeSquare(const ImageSource *source, uint16_t *out, int size);

#endif /* NUNO_IMAGE_H */
