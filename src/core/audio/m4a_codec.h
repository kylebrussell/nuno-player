#ifndef NUNO_M4A_CODEC_H
#define NUNO_M4A_CODEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What decoder_m4a.c needs from a codec: packets in, audio out. */
typedef struct M4aCodec M4aCodec;
struct M4aCodec {
    uint32_t rate;
    uint32_t channels;
    uint32_t packet_frames; /* what a packet decodes to */
    uint32_t delay;         /* frames that the decoder adds in front */
    uint32_t warm_up;       /* packets to decode first after a seek */
    uint32_t intro;         /* before those, this many from the start of the file */
    uint8_t *input;         /* put the next packet here */
    size_t input_room;

    /* Decode the packet in `input`; a size of 0 gets out what is still inside.
     * Returns the number of frames, 0 if the packet is damaged. */
    size_t (*decode)(M4aCodec *codec, size_t size);
    /* Convert `frames` frames of what the last call decoded. */
    void (*get)(const M4aCodec *codec, size_t first, float *out, size_t frames);
    /* Forget everything, before continuing somewhere else. */
    void (*reset)(M4aCodec *codec);
    void (*close)(M4aCodec *codec);
};

/* `config` comes from the file: 24 bytes for ALAC, an AudioSpecificConfig for
 * AAC. NULL if it makes no sense or if there is not enough memory. */
M4aCodec *AlacCodec_Open(const uint8_t *config);
M4aCodec *AacCodec_Open(const uint8_t *config, uint32_t size);
/* AAC only: decode the first packet to find out what comes out. */
bool AacCodec_Probe(M4aCodec *codec, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* NUNO_M4A_CODEC_H */
