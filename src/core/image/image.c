#include "image_private.h"

#include <string.h>

/* --- Input ------------------------------------------------------------ */

bool ImageInput_KeepGoing(ImageInput *in) {
    const ImageSource *source = in->source;
    if (!in->stopped && source->keep_going && !source->keep_going(source->context)) {
        in->stopped = true;
        in->finished = true;
        in->next = in->end;
    }
    return !in->stopped;
}

int ImageInput_Refill(ImageInput *in) {
    if (in->finished || !ImageInput_KeepGoing(in)) {
        return -1;
    }
    size_t count = in->source->read(in->source->context, in->buffer, IMAGE_INPUT_BYTES);
    if (count < IMAGE_INPUT_BYTES) {
        in->finished = true;
    } else {
        count = IMAGE_INPUT_BYTES;
    }
    in->next = in->buffer;
    in->end = in->buffer + count;
    return count > 0u ? *in->next++ : -1;
}

bool ImageInput_Read(ImageInput *in, uint8_t *out, size_t bytes) {
    for (size_t i = 0u; i < bytes; ++i) {
        int byte = ImageInput_Byte(in);
        if (byte < 0) {
            return false;
        }
        out[i] = (uint8_t)byte;
    }
    return true;
}

bool ImageInput_Skip(ImageInput *in, size_t bytes) {
    while (bytes > 0u) {
        if (ImageInput_Byte(in) < 0) {
            return false;
        }
        --bytes;
        size_t ready = (size_t)(in->end - in->next);
        ready = ready < bytes ? ready : bytes;
        in->next += ready;
        bytes -= ready;
    }
    return true;
}

/* --- Work memory ------------------------------------------------------ */

void *ImageWork_Take(ImageWork *work, size_t bytes) {
    if (bytes > work->left || ((bytes + 7u) & ~(size_t)7u) > work->left) {
        return NULL;
    }
    bytes = (bytes + 7u) & ~(size_t)7u;
    uint8_t *memory = work->next;
    work->next += bytes;
    work->left -= bytes;
    memset(memory, 0, bytes);
    return memory;
}

/* --- Entry point ------------------------------------------------------ */

ImageResult Image_DecodeSquare(const ImageSource *source, uint16_t *out, int size) {
    static const uint8_t png[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (!source || !source->read || !source->work || !out || size <= 0 || size > IMAGE_MAX_SIZE) {
        return IMAGE_UNSUPPORTED;
    }
    ImageWork work = { .next = source->work, .left = source->work_bytes };
    ImageInput in = { .source = source, .buffer = ImageWork_Take(&work, IMAGE_INPUT_BYTES) };
    if (!in.buffer) {
        return IMAGE_TOO_LARGE;
    }

    ImageResult result = IMAGE_CORRUPT;
    uint8_t head[8];
    if (ImageInput_Read(&in, head, 2u)) {
        if (head[0] == 0xFFu && head[1] == 0xD8u) {
            result = ImageJpeg_Decode(&in, &work, out, size);
        } else if (ImageInput_Read(&in, head + 2, 6u) && memcmp(head, png, 8u) == 0) {
            result = ImagePng_Decode(&in, &work, out, size);
        }
    }
    return in.stopped ? IMAGE_STOPPED : result;
}
