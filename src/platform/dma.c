#include "nuno/dma.h"

#include "nuno/audio_buffer.h"
#include "nuno/audio_i2s.h"
#include "nuno/audio_task.h"

#include <string.h>

/*
 * Audio transport for the device. The DMA plays s_ring in a loop; each time it
 * finishes one half, the interrupt refills that half from AudioBuffer. This is
 * the counterpart of audio_callback() in the simulator.
 */

/* 512 frames is 11.6 ms at 44.1 kHz. */
#define HALF_FRAMES 512u
#define HALF_WORDS  (HALF_FRAMES * AUDIO_OUT_CHANNELS)

static int32_t s_ring[2u * HALF_WORDS];
static size_t s_offset = 0u; /* samples already taken from the active buffer */
static bool s_running = false;

/* Runs in the DMA interrupt, or in a task while the DMA is stopped. */
static void refill(int half) {
    int32_t *out = &s_ring[(size_t)half * HALF_WORDS];
    size_t written = 0u;

    while (written < HALF_WORDS) {
        if (s_offset >= AUDIO_BUFFER_SIZE) {
            if (!AudioBuffer_Done()) {
                break; /* silence, until there is more or another stream starts */
            }
            s_offset = 0u;
        }
        const int32_t *active = AudioBuffer_GetBuffer();
        if (!active) {
            break;
        }
        size_t count = AUDIO_BUFFER_SIZE - s_offset;
        if (count > HALF_WORDS - written) {
            count = HALF_WORDS - written;
        }
        memcpy(&out[written], &active[s_offset], count * sizeof(out[0]));
        written += count;
        s_offset += count;
    }
    while (written < HALF_WORDS) {
        out[written++] = 0;
    }
}

bool DMA_Init(void) {
    return AudioI2S_Init(refill) && AudioTask_Start();
}

bool DMA_Reconfigure(uint32_t sample_rate, uint8_t bit_depth) {
    /* The DAC sets the rate and slots are always 32 bits wide. */
    (void)sample_rate;
    (void)bit_depth;
    DMA_StopTransfer();
    return true;
}

bool DMA_StartTransfer(void *data, size_t len) {
    (void)data; /* always the active AudioBuffer */
    (void)len;
    if (s_running) {
        return true;
    }
    refill(0);
    refill(1);
    s_running = AudioI2S_Start(s_ring, 2u * HALF_WORDS);
    return s_running;
}

bool DMA_StartAudioStreaming(void) {
    return DMA_StartTransfer(NULL, 0u);
}

void DMA_PauseTransfer(void) {
    if (s_running) {
        s_running = false;
        AudioI2S_Stop();
    }
}

void DMA_StopTransfer(void) {
    DMA_PauseTransfer();
    s_offset = 0u; /* the next start is a new stream */
}
