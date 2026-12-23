#ifndef NUNO_AUDIO_BUFFER_H
#define NUNO_AUDIO_BUFFER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Producer / consumer contract (read before touching the double buffer)
 * --------------------------------------------------------------------
 * Two parties touch g_buffer concurrently:
 *
 *   PRODUCER  - fill_buffer(), reached from the audio-task / DMA-complete
 *               path (in the sim: whoever calls AudioBuffer_Done()). It is the
 *               SOLE writer of the blocks' data, end_of_stream and the buffer
 *               state. It only ever writes blocks the consumer has given back.
 *   CONSUMER  - the audio output callback / future DMA ISR. In the sim this is
 *               the SDL audio thread, which calls AudioBuffer_GetBuffer() to
 *               read the *active* index, then AudioBuffer_Done() to advance.
 *
 * Synchronisation is lock-free (no blocking in the consumer path). The shared
 * scalars that cross the producer/consumer boundary - 'active', the per-index
 * 'valid_frames', 'end_of_stream' and 'state' - are C11 atomics. A block changes
 * hands through its 'valid_frames': the consumer sets it to zero when it gives
 * the block back, and the producer stores the new count (release ordering) once
 * the data is written; AudioBuffer_Done() does not move on to a block (acquire
 * ordering) before that. If the producer is late, Done() returns false, the
 * consumer plays silence and asks again.
 *
 * Single-writer-per-index is the load-bearing invariant: the producer fills
 * just-consumed (inactive) blocks while the consumer drains another, so the
 * sample data never needs per-sample atomics. Preserve that if you add a second
 * producer.
 *
 * There are two blocks at up to 48 kHz and more above, so that the time in hand
 * does not shrink (see audio_buffer.c).
 *
 * The volume target (AudioBuffer_SetVolume) may be set from a control thread
 * different from the producer; it is an atomic scalar read by the producer.
 */

struct FormatDecoder;  // Forward declaration
typedef struct FormatDecoder FormatDecoder;

#define AUDIO_OUT_CHANNELS 2U
#define AUDIO_BUFFER_SIZE 4096U
#define AUDIO_BUFFER_FRAMES (AUDIO_BUFFER_SIZE / AUDIO_OUT_CHANNELS)
#define AUDIO_BUFFER_BYTES (AUDIO_BUFFER_SIZE * sizeof(int32_t))
#define AUDIO_BUFFER_LOW_WATER_MARK (AUDIO_BUFFER_FRAMES / 4U)

typedef enum {
    BUFFER_STATE_EMPTY,
    BUFFER_STATE_READY,
    BUFFER_STATE_PLAYING,
    BUFFER_STATE_UNDERRUN,
    BUFFER_STATE_END_OF_STREAM
} BufferState;

typedef struct {
    size_t total_samples;
    size_t underruns;
    uint32_t last_transition_time_ms;
    float average_utilisation;
} AudioBufferStats;

typedef struct {
    size_t read_errors;
    size_t retry_successes;
    size_t total_underruns;
} AudioBufferErrorStats;

bool AudioBuffer_Init(void);
void AudioBuffer_Cleanup(void);

bool AudioBuffer_StartPlayback(void);

/* The active block: interleaved stereo, left-justified in 32 bits. */
int32_t *AudioBuffer_GetBuffer(void);

/* Move on to the next block. False at the end of the stream, or if the next
 * block is not ready yet: play silence and try again. */
bool AudioBuffer_Done(void);
void AudioBuffer_HalfDone(void);
bool AudioBuffer_ProcessComplete(void);

/*
 * Producer / consumer decoupling
 * ------------------------------
 * Decoding (fill_buffer) must NOT run in the consumer context - on hardware the
 * consumer is the DMA-complete ISR, and doing filesystem reads / decode there is
 * a hard real-time violation; in the sim it is the SDL audio callback. To keep
 * one model across both, register a producer "wake" callback. When one is set,
 * AudioBuffer_Done() (consumer/ISR) only flips the active buffer, marks the
 * just-freed buffer for refill, and calls the wake - it does NOT decode. A
 * dedicated producer (a thread in the sim, a FreeRTOS task on hardware) then
 * calls AudioBuffer_Service() to do the actual decode/fill off the audio path.
 *
 * The wake runs in the consumer/ISR context, so it must be ISR-safe and
 * non-blocking (e.g. give a semaphore / signal a condvar). Pass NULL to restore
 * inline synchronous filling inside Done() (the simple/back-compat path used by
 * callers that have no separate producer).
 *
 * Priming (AudioBuffer_StartPlayback), seek and underrun recovery still fill
 * synchronously: they run on the control thread before/around the audio path,
 * not in the consumer/ISR.
 */
void AudioBuffer_SetProducerWake(void (*wake)(void));

/* Producer entry point: refill any buffer the consumer freed via
 * AudioBuffer_Done(). Call from the producer thread/task only. Decodes the next
 * block(s); a no-op when nothing is pending, so spurious wakes are harmless. */
void AudioBuffer_Service(void);

void AudioBuffer_Update(void);
bool AudioBuffer_IsUnderThreshold(void);
void AudioBuffer_HandleUnderrun(void);

bool AudioBuffer_Seek(size_t position_in_samples);
void AudioBuffer_Pause(void);

BufferState AudioBuffer_GetState(void);
void AudioBuffer_ResetBufferStats(void);
void AudioBuffer_GetBufferStats(AudioBufferStats *stats);

void AudioBuffer_GetErrorStats(AudioBufferErrorStats *stats);
void AudioBuffer_ResetErrorStats(void);

void AudioBuffer_GetUnderrunDetails(uint32_t *timestamp_ms,
                                    size_t *samples_lost,
                                    uint32_t *recovery_time_ms);
void AudioBuffer_RegisterUnderrunCallback(void (*callback)(void));

void AudioBuffer_ConfigureThresholds(size_t low_threshold, size_t high_threshold);
void AudioBuffer_GetThresholdConfig(size_t *low_threshold,
                                    size_t *high_threshold,
                                    float *percentage);

void AudioBuffer_ConfigureReadChunks(size_t min_size,
                                     size_t max_size,
                                     size_t optimal_size);
void AudioBuffer_GetReadChunkConfig(size_t *min_size,
                                    size_t *max_size,
                                    size_t *optimal_size);

void AudioBuffer_ConfigureSampleRate(uint32_t source_rate, uint32_t target_rate);
void AudioBuffer_GetSampleRateConfig(uint32_t *source_rate,
                                     uint32_t *target_rate,
                                     bool *conversion_enabled,
                                     float *ratio);

void AudioBuffer_ConfigureSampleFormat(uint8_t bits_per_sample,
                                       bool is_float,
                                       bool is_signed);
void AudioBuffer_GetSampleFormat(uint8_t *bits_per_sample,
                                 bool *is_float,
                                 bool *is_signed,
                                 uint8_t *bytes_per_sample);

bool AudioBuffer_Flush(bool reset_stats);

bool AudioBuffer_PrepareCrossfade(uint32_t fade_samples);
bool AudioBuffer_StartCrossfade(void);
bool AudioBuffer_GetNextTrackSamples(int16_t *buffer, size_t samples);
bool AudioBuffer_CompleteCrossfade(void);

bool AudioBuffer_PrepareGaplessTransition(void);

bool AudioBuffer_HasNextTrack(void);
void AudioBuffer_SetNextTrackAvailability(bool available,
                                          size_t remaining_tracks);

bool AudioBuffer_SetDecoder(FormatDecoder* decoder);
void AudioBuffer_ClearDecoder(void);
FormatDecoder* AudioBuffer_GetDecoder(void);

/* Seconds played of the current track. Safe to call from any thread. */
uint32_t AudioBuffer_GetTrackSeconds(void);

/* ----------------------------------------------------------------------------
 * Software master volume
 *
 * Gain is applied by the producer (fill_buffer) as float frames are converted
 * to 32-bit samples. The target is set as a 0..100 percentage and mapped
 * through a mild perceptual (quadratic) curve: gain = (percent/100)^2. 100%
 * is bit-exact passthrough for sources of up to 24 bits. The target
 * is an atomic scalar so it may be set from a thread other than the producer;
 * the producer ramps the applied gain toward the target across each block to
 * avoid zipper noise on abrupt changes.
 * -------------------------------------------------------------------------- */
void AudioBuffer_SetVolume(uint8_t percent);
uint8_t AudioBuffer_GetVolume(void);

/* ----------------------------------------------------------------------------
 * Gapless playback
 *
 * When the active decoder reaches EOF mid-fill, the producer asks the
 * registered provider for the next track's decoder and keeps filling the same
 * output buffer from it - no silence gap, no underrun-stop. The provider
 * (installed by the pipeline) is responsible for advancing the music library
 * and returning an opened FormatDecoder for the next track, or NULL at the end
 * of the library. Returning NULL lets the buffer drain cleanly to end-of-stream.
 *
 * Each successful transition increments an atomic sequence counter so the
 * UI can poll for "Now Playing" changes without the buffer touching UI code.
 * -------------------------------------------------------------------------- */
typedef FormatDecoder* (*AudioBufferNextTrackProvider)(void* user_data);
void AudioBuffer_SetNextTrackProvider(AudioBufferNextTrackProvider provider,
                                      void* user_data);

/* Monotonic count of gapless track transitions performed by the producer. */
uint32_t AudioBuffer_GetTrackChangeCount(void);

/*
 * Returns true exactly once per gapless transition: it reports whether the
 * track-change counter advanced since the previous call and latches the new
 * value. Intended for a UI poll loop to refresh "Now Playing".
 */
bool AudioBuffer_ConsumeTrackChanged(void);

/* ----------------------------------------------------------------------------
 * Crossfade
 *
 * Crossfade is an opt-in extension of the gapless machinery. When enabled and
 * the active decoder hits EOF, instead of an instant decoder swap the producer
 * overlap-mixes the TAIL of the outgoing track (the last `fade` frames it
 * already emitted, kept in a producer-local ring) with the HEAD of the
 * incoming track decoded from the next-track provider. The outgoing tail is
 * faded out and the incoming head faded in over the fade window using an
 * equal-power (cos/sin) curve, which keeps the summed energy roughly constant
 * and avoids the mid-fade loudness dip a linear fade produces.
 *
 * Set the fade length in frames (at the output sample rate). 0 disables
 * crossfade and restores the exact hard-cut gapless behaviour. The ring takes
 * four bytes per frame from the heap for as long as a length is set; if there is
 * no room for it, crossfade is switched off and false is returned. Like
 * AudioBuffer_SetDecoder(), this must not run at the same time as the producer:
 * hold AudioTask_Lock().
 * -------------------------------------------------------------------------- */
bool AudioBuffer_SetCrossfadeFrames(uint32_t frames);
uint32_t AudioBuffer_GetCrossfadeFrames(void);

#endif /* NUNO_AUDIO_BUFFER_H */
