#ifndef AUDIO_PIPELINE_H
#define AUDIO_PIPELINE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "nuno/music_catalog.h"

#define SAMPLE_RATE 44100  // or whatever your sample rate is

// Pipeline state enumeration
typedef enum {
    PIPELINE_STATE_STOPPED,
    PIPELINE_STATE_PLAYING,
    PIPELINE_STATE_PAUSED,
    PIPELINE_STATE_TRANSITIONING
} PipelineState;

// Pipeline configuration structure
typedef struct {
    uint32_t sample_rate;    // Sample rate in Hz (e.g., 44100, 48000)
    uint8_t bit_depth;       // Bit depth (e.g., 16, 24, 32)
    bool gapless_enabled;    // Enable gapless playback transitions
    bool crossfade_enabled;  // Enable crossfade during track transitions
} AudioPipelineConfig;

/**
 * @brief Initialize the audio pipeline
 * @return true if initialization successful, false otherwise
 */
bool AudioPipeline_Init(void);

/**
 * @brief Start audio playback
 * @return true if playback started successfully, false otherwise
 */
bool AudioPipeline_Play(void);

/**
 * @brief Pause audio playback
 * @return true if paused successfully, false otherwise
 */
bool AudioPipeline_Pause(void);

/**
 * @brief Stop audio playback
 * @return true if stopped successfully, false otherwise
 */
bool AudioPipeline_Stop(void);

/**
 * @brief Skip to next track
 * @return true if skip initiated successfully, false otherwise
 */
bool AudioPipeline_Skip(void);
bool AudioPipeline_Previous(void);

bool AudioPipeline_PlayTrack(size_t track_index);

/**
 * @brief Make a list of songs the queue and play from one of its rows
 * @param list A playable list from the music catalog
 * @param track_index Row to start from
 * @return true if playback started, false otherwise
 */
bool AudioPipeline_PlayList(const MusicList *list, size_t track_index);

/**
 * @brief Get a list ready to go on from a place in one of its songs, paused
 * @param list A playable list from the music catalog
 * @param track_index Row to start from
 * @param seconds How far into that song
 * @return true if AudioPipeline_Play() will go on from there
 */
bool AudioPipeline_CueList(const MusicList *list, size_t track_index, uint32_t seconds);

/**
 * @brief Call after changing shuffle or repeat
 */
void AudioPipeline_QueueChanged(void);

/**
 * @brief Play every track at about the same loudness, where its file says how
 */
void AudioPipeline_SetSoundCheck(bool enabled);

/**
 * @brief Set audio volume
 *
 * Sets the software master volume applied by the buffer producer to the PCM
 * stream (0-100). 100 is bit-exact passthrough. A mild quadratic perceptual
 * curve maps the percentage to gain; the producer ramps toward the target per
 * block to avoid zipper noise. Also forwarded to the (stubbed) hardware codec.
 *
 * @param volume Volume level (0-100, clamped)
 * @return true if volume set successfully, false otherwise
 */
bool AudioPipeline_SetVolume(uint8_t volume);

/**
 * @brief Get the current software master volume (0-100).
 */
uint8_t AudioPipeline_GetVolume(void);

/**
 * @brief Poll whether a gapless track transition has occurred.
 *
 * Returns true exactly once per gapless transition performed by the buffer
 * producer, latching the new value. A UI poll loop can use this to refresh the
 * "Now Playing" view after the pipeline seamlessly advances tracks on EOF,
 * without the audio core depending on any UI code.
 *
 * @return true if the active track changed since the previous call
 */
bool AudioPipeline_ConsumeTrackChanged(void);

/**
 * @brief Monotonic count of gapless track transitions since init.
 *
 * Alternative to AudioPipeline_ConsumeTrackChanged() for callers that prefer to
 * track the sequence value themselves.
 */
uint32_t AudioPipeline_GetTrackChangeCount(void);

/**
 * @brief Configure pipeline parameters
 * @param config Pointer to configuration structure
 * @return true if configuration successful, false otherwise
 */
bool AudioPipeline_Configure(const AudioPipelineConfig* config);

/**
 * @brief Get current pipeline state
 * @return Current state of the pipeline
 */
PipelineState AudioPipeline_GetState(void);

/**
 * @brief Handle buffer underrun condition
 */
void AudioPipeline_HandleUnderrun(void);

/**
 * @brief Handle end of file condition
 * 
 * This function is called by the audio buffer system when it detects
 * the end of the current audio file. It should handle transitioning
 * to the next track if available, or stopping playback if at the end
 * of the playlist.
 */
void AudioPipeline_HandleEndOfFile(void);

// Add these declarations at the end of the header file, before the #endif

// Callback function type for state changes
typedef void (*PipelineStateCallback)(PipelineState oldState, PipelineState newState);

/**
 * @brief Register a callback for pipeline state changes
 * @param callback Function to be called when pipeline state changes
 */
void AudioPipeline_RegisterStateCallback(PipelineStateCallback callback);

/**
 * @brief Unregister the state change callback
 */
void AudioPipeline_UnregisterStateCallback(void);

/**
 * @brief Process crossfade between current and next track
 *
 * This function handles the mixing of audio samples during track transitions
 * when crossfade is enabled. It should be called by the audio processing loop
 * for each buffer of samples.
 *
 * @param buffer Pointer to the current audio buffer
 * @param samples Number of samples in the buffer
 */
void AudioPipeline_ProcessCrossfade(int16_t* buffer, size_t samples);

/**
 * @brief Configure crossfade between consecutive tracks.
 *
 * When set to a non-zero duration, the tail of an ending track is overlap-mixed
 * with the head of the next track over the given window using an equal-power
 * (cos/sin) curve, instead of the default hard-cut gapless transition. The fade
 * is performed by the audio buffer producer; the actual length is clamped to an
 * internal maximum and to the length of a track shorter than the window.
 *
 * Passing 0 disables crossfade and restores the exact gapless behaviour, which
 * is the default - nothing regresses unless crossfade is explicitly enabled.
 *
 * @param milliseconds Crossfade duration in ms (0 = disabled). Uses the
 *                     currently configured sample rate to convert to frames.
 * @return false if there is not enough memory for it
 */
bool AudioPipeline_SetCrossfade(uint16_t milliseconds);

/**
 * @brief Get the configured crossfade duration in milliseconds (0 = disabled).
 */
uint16_t AudioPipeline_GetCrossfade(void);

/**
 * @brief Seek to a specific sample position in the audio stream
 * 
 * Performs a coordinated seek operation that:
 * 1. Safely stops ongoing playback
 * 2. Seeks the underlying buffer system
 * 3. Restarts playback if previously playing
 * 
 * @param sample_position Target sample position to seek to
 * @return true if seek operation was successful, false otherwise
 */
bool AudioPipeline_Seek(size_t sample_position);

/**
 * @brief The same, in seconds from the start of the track
 */
bool AudioPipeline_SeekSeconds(uint32_t seconds);

/**
 * @brief Reconfigure audio format during playback
 * 
 * This function handles real-time changes to sample rate or bit depth,
 * ensuring proper buffer draining and DAC reconfiguration.
 * 
 * @param new_sample_rate New sample rate in Hz
 * @param new_bit_depth New bit depth (8, 16, 24, or 32)
 * @return true if reconfiguration successful, false otherwise
 */
bool AudioPipeline_ReconfigureFormat(uint32_t new_sample_rate, uint8_t new_bit_depth);

// Add this after the PipelineStateCallback definition
// Callback function type for end of playlist notification
typedef void (*EndOfPlaylistCallback)(void);

/**
 * @brief Register a callback for end of playlist notification
 * @param callback Function to be called when the end of playlist is reached
 */
void AudioPipeline_RegisterEndOfPlaylistCallback(EndOfPlaylistCallback callback);

/**
 * @brief Unregister the end of playlist callback
 */
void AudioPipeline_UnregisterEndOfPlaylistCallback(void);

/**
 * @brief Reset end of playlist flag
 * 
 * Call this when loading a new playlist to clear the end-of-playlist state
 */
void AudioPipeline_ResetEndOfPlaylistFlag(void);

/**
 * @brief Check if end of playlist has been reached
 * @return true if the end of playlist has been reached, false otherwise
 */
bool AudioPipeline_IsEndOfPlaylistReached(void);

void AudioPipeline_SynchronizeState(void);
void AudioPipeline_NotifyTransitionComplete(void);
void AudioPipeline_NotifyCrossfadeComplete(void);

#endif /* AUDIO_PIPELINE_H */
