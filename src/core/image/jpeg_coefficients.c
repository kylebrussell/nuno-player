#include "image_private.h"

/*
 * A block is a list of the coefficients that are not zero, each as
 *     1, steps from the one before, and for COEF_KEEP the magnitude and sign
 * and a 0 at the end. Numbers are Elias gamma codes: as many zeros as there are
 * bits after the leading one, then the number.
 */

/* `value` must not be 0. */
static inline int leading_zeros(uint32_t value) {
#ifdef __GNUC__
    return __builtin_clz(value);
#else
    int zeros = 0;
    for (; !(value & 0x80000000u); value <<= 1) {
        zeros++;
    }
    return zeros;
#endif
}

/* Left for finishing streams and for rewriting them in a shorter form. */
#define RESERVED_CHUNKS 8u

/* --- Chunks ----------------------------------------------------------- */

void CoefStore_Init(CoefStore *store, void *memory, size_t bytes) {
    size_t count = bytes / sizeof(store->chunks[0]);
    if (count > COEF_NONE) {
        count = COEF_NONE;
    }
    store->chunks = memory;
    store->free = count > 0u ? 0u : COEF_NONE;
    store->free_count = (uint16_t)count;
    for (size_t i = 0u; i < count; ++i) {
        store->chunks[i][0] = (uint16_t)(i + 1u < count ? i + 1u : COEF_NONE);
    }
}

static void free_chunk(CoefStore *store, uint16_t chunk) {
    store->chunks[chunk][0] = store->free;
    store->free = chunk;
    store->free_count++;
}

static void free_chain(CoefStore *store, uint16_t chunk) {
    while (chunk != COEF_NONE) {
        uint16_t next = store->chunks[chunk][0];
        free_chunk(store, chunk);
        chunk = next;
    }
}

/* --- Reading ---------------------------------------------------------- */

CoefReader CoefReader_Open(CoefStore *store, uint16_t stream) {
    return (CoefReader){ .store = store, .chunk = stream, .at = 1u };
}

void CoefReader_Close(CoefReader *reader) {
    free_chain(reader->store, reader->chunk);
    reader->chunk = COEF_NONE;
}

/* Afterwards at least 17 bits are ready, zeros if the stream has ended. */
static inline void fill(CoefReader *reader) {
    if (reader->bits > 16) {
        return;
    }
    uint32_t word = 0u;
    if (reader->chunk != COEF_NONE) {
        const uint16_t *chunk = reader->store->chunks[reader->chunk];
        word = chunk[reader->at++];
        if (reader->at == COEF_CHUNK_WORDS) {
            uint16_t next = chunk[0];
            free_chunk(reader->store, reader->chunk);
            reader->chunk = next;
            reader->at = 1u;
        }
    }
    reader->window |= word << (16 - reader->bits);
    reader->bits += 16;
}

static inline uint32_t take(CoefReader *reader, int count) {
    uint32_t value = reader->window >> (32 - count);
    reader->window <<= count;
    reader->bits -= count;
    return value;
}

void CoefReader_Next(CoefReader *reader, const CoefFormat *format, bool inside, CoefBlock *block) {
    const uint8_t *use = format->use[inside];
    CoefReader in = *reader;
    uint32_t position = 0u;
    for (;;) {
        fill(&in);
        if (!(in.window & 0x80000000u)) {
            (void)take(&in, 1);
            break;
        }
        /* At most 12 bits, as there are only 63 positions. */
        int zeros = leading_zeros((in.window << 1) | (1u << 26));
        position += take(&in, 2 * zeros + 2) & ((2u << zeros) - 1u);
        if (position > 63u) {
            break; /* cannot happen: these are our own streams */
        }
        int32_t value = 1;
        if (use[position] == COEF_KEEP) {
            fill(&in);
            zeros = leading_zeros(in.window | (1u << 16));
            (void)take(&in, zeros + 1);
            fill(&in);
            uint32_t rest = (1u << (zeros + 2)) | take(&in, zeros + 2); /* sign last */
            fill(&in);
            value = (int32_t)(((rest >> 1) - 1u) << format->shift[position]);
            value = (rest & 1u) ? -value : value;
        }
        block->value[position] = value;
        block->last = (int)position;
    }
    *reader = in;
}

/* --- Writing ---------------------------------------------------------- */

CoefWriter CoefWriter_Open(CoefStore *store, bool shrinking) {
    return (CoefWriter){ .store = store, .head = COEF_NONE, .chunk = COEF_NONE,
                         .at = COEF_CHUNK_WORDS, .shrinking = shrinking };
}

static void put_word(CoefWriter *writer, uint16_t word) {
    CoefStore *store = writer->store;
    if (writer->at == COEF_CHUNK_WORDS) {
        uint16_t chunk = store->free;
        if (writer->full || chunk == COEF_NONE ||
            (!writer->shrinking && store->free_count <= RESERVED_CHUNKS)) {
            writer->full = true;
            return;
        }
        store->free = store->chunks[chunk][0];
        store->free_count--;
        store->chunks[chunk][0] = COEF_NONE;
        if (writer->chunk == COEF_NONE) {
            writer->head = chunk;
        } else {
            store->chunks[writer->chunk][0] = chunk;
        }
        writer->chunk = chunk;
        writer->at = 1u;
    }
    store->chunks[writer->chunk][writer->at++] = word;
}

/* `count` is at most 16. */
static inline void put(CoefWriter *writer, uint32_t value, int count) {
    writer->window = (writer->window << count) | value;
    writer->bits += count;
    if (writer->bits >= 16) {
        writer->bits -= 16;
        put_word(writer, (uint16_t)(writer->window >> writer->bits));
    }
}

bool CoefWriter_Next(CoefWriter *writer, const CoefFormat *format, bool inside, const CoefBlock *block) {
    const uint8_t *use = format->use[inside];
    const CoefWriter before = *writer;
    int previous = 0;
    for (int position = 1; position <= block->last; ++position) {
        int32_t value = block->value[position];
        if (value == 0 || use[position] == COEF_DROP) {
            continue;
        }
        uint32_t steps = (uint32_t)(position - previous);
        int zeros = 31 - leading_zeros(steps);
        put(writer, (2u << (2 * zeros)) | steps, 2 * zeros + 2);
        previous = position;
        if (use[position] == COEF_KEEP) {
            /* Two values share a code, told apart by the bit before the sign. */
            uint32_t magnitude = (uint32_t)(value < 0 ? -value : value) >> format->shift[position];
            magnitude = magnitude > 0xFFFEu ? 0xFFFEu : magnitude;
            uint32_t code = (magnitude + 1u) << 1 | (value < 0 ? 1u : 0u);
            zeros = 29 - leading_zeros(code);
            put(writer, 1u, zeros + 1);
            put(writer, code & ((4u << zeros) - 1u), zeros + 2);
        }
    }
    put(writer, 0u, 1);

    if (writer->full) { /* take back what was written of this block */
        CoefStore *store = writer->store;
        if (before.chunk == COEF_NONE) {
            free_chain(store, writer->head);
        } else {
            free_chain(store, store->chunks[before.chunk][0]);
            store->chunks[before.chunk][0] = COEF_NONE;
        }
        *writer = before;
        return false;
    }
    return true;
}

uint16_t CoefWriter_Close(CoefWriter *writer) {
    writer->shrinking = true;
    if (writer->bits > 0) {
        put(writer, 0u, 16 - writer->bits);
    }
    return writer->head;
}

void CoefBlock_Clear(CoefBlock *block) {
    /* In steps, because small C libraries have a slow memset. */
    for (int32_t *value = block->value; value <= block->value + block->last; value += 4) {
        value[0] = value[1] = value[2] = value[3] = 0;
    }
    block->last = 0;
}
