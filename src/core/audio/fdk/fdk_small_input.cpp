/*
 * Compiled in place of the AAC decoder's own tpdec_lib.cpp, which sets aside 32 KB
 * for the packets of a stream. Ours come one at a time, up to MAX_INPUT bytes of
 * aac_codec.c. The size must be a power of two.
 */
#include "FDK_bitstream.h"
#include "genericStds.h"

enum { STREAM_BYTES = 8192 * 4, PACKET_BYTES = 2048 };

static inline void init_bits(HANDLE_FDK_BITSTREAM stream, UCHAR *buffer, UINT size, UINT bits,
                             FDK_BS_CFG config = BS_READER) {
    FDKinitBitStream(stream, buffer, size == STREAM_BYTES ? (UINT)PACKET_BYTES : size, bits, config);
}
#define FDKinitBitStream init_bits

#undef C_ALLOC_MEM
#define C_ALLOC_MEM(name, type, count)                                                                  \
    type *Get##name(int) {                                                                              \
        return (type *)FDKcalloc((count) == STREAM_BYTES ? PACKET_BYTES : (count), sizeof(type));       \
    }                                                                                                   \
    void Free##name(type **p) {                                                                         \
        FDKfree(*p);                                                                                    \
        *p = NULL;                                                                                      \
    }

#include "tpdec_lib.cpp"
