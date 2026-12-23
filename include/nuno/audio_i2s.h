#ifndef NUNO_AUDIO_I2S_H
#define NUNO_AUDIO_I2S_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * I2S output on SAI2 block B, streaming a ring buffer by DMA until stopped.
 *
 * The DAC generates both I2S clocks, so nothing here depends on the sample
 * rate, and the bus only moves while the DAC is powered up.
 */

/* Runs in the DMA interrupt each time one half of the ring has been sent.
 * `half` is 0 or 1. */
typedef void (*AudioI2SRefill)(int half);

bool AudioI2S_Init(AudioI2SRefill refill);

/* `words` counts 32-bit slots across the whole ring. */
bool AudioI2S_Start(const int32_t *ring, size_t words);
void AudioI2S_Stop(void);

#endif /* NUNO_AUDIO_I2S_H */
