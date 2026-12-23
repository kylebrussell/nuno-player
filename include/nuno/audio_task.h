#ifndef NUNO_AUDIO_TASK_H
#define NUNO_AUDIO_TASK_H

#include <stdbool.h>

/*
 * Hardware audio producer task (FreeRTOS).
 *
 * This is the embedded counterpart to the simulator's producer thread
 * (src/platform/sim/platform_sim.c). It implements the same single playback
 * model: the DMA transfer-complete ISR is the CONSUMER signal - it calls
 * AudioBuffer_Done(), which (because a producer wake is registered here) only
 * flips the active buffer and gives this task's semaphore from the ISR; it does
 * NOT decode. This task then wakes and calls AudioBuffer_Service() to decode and
 * refill the freed buffer off the ISR - no filesystem reads or decode in
 * interrupt context.
 *
 * Call AudioTask_Start() once during audio bring-up (DMA_Init does this). It
 * creates the semaphore + task and registers the ISR-safe producer wake.
 */
bool AudioTask_Start(void);

/*
 * Stack for a task that opens or decodes music. MP3 needs the most: 18 KB,
 * counted with GCC's -fcallgraph-info=su. Count again after changing a decoder.
 * Fraunhofer's AAC decoder took 50 KB until fdk_less_stack.cpp. What stacks do not
 * take is there for the decoders: some 250 KB, and a change of track between any
 * two kinds of file was tested with 230.
 */
#define NUNO_DECODER_STACK_BYTES (28u * 1024u)

/*
 * Playback state (library position, decoder, buffers) is changed by the UI task
 * when a button is pressed and by the producer task when a track ends. Hold this
 * around any AudioPipeline_* call. The producer holds it while it decodes.
 */
void AudioTask_Lock(void);
void AudioTask_Unlock(void);

#endif /* NUNO_AUDIO_TASK_H */
