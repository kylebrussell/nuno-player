#ifndef DMA_H
#define DMA_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

/*
 * Audio transport. On the device this is SAI2 fed by a circular GPDMA ring
 * (src/platform/dma.c); in the simulator it is an SDL audio device
 * (src/platform/sim/platform_sim.c). Both pull PCM from AudioBuffer.
 */

// Initialize the audio transport and start the decode task/thread
bool DMA_Init(void);

// Change sample rate/bit depth. Leaves streaming stopped.
bool DMA_Reconfigure(uint32_t sample_rate, uint8_t bit_depth);

// Start streaming from AudioBuffer
bool DMA_StartTransfer(void *data, size_t len);
bool DMA_StartAudioStreaming(void);

// Stop streaming
void DMA_StopTransfer(void);

// Temporarily pause streaming; DMA_StartTransfer() resumes it
void DMA_PauseTransfer(void);

#endif // DMA_H
