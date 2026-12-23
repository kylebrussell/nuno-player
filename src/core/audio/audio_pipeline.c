#include "nuno/audio_pipeline.h"

#include "nuno/audio_buffer.h"
#include "nuno/dma.h"
#include "nuno/audio_codec.h"
#include "nuno/format_decoder.h"
#include "nuno/music_library.h"
#include "nuno/platform.h"

#include <stdio.h>
#include <string.h>

#if !defined(PATH_MAX)
#define PATH_MAX 512
#endif

typedef struct {
    AudioPipelineConfig config;
    PipelineState state;
    PipelineStateCallback state_callback;
    EndOfPlaylistCallback playlist_callback;
    bool end_of_playlist;
    bool transition_pending;
    uint16_t crossfade_ms;  // requested crossfade duration; 0 == disabled
    uint8_t volume;         // what the user set, wherever it is applied
} AudioPipelineContext;

static AudioPipelineContext g_pipeline;

static void set_state(PipelineState new_state);
static bool ensure_buffer_ready(void);
static void configure_codec(uint32_t sample_rate, uint8_t bit_depth);
static void update_next_track_status(void);
static FormatDecoder* open_decoder_for_current_track(void);
static FormatDecoder* gapless_next_track_provider(void* user_data);
static void apply_crossfade_frames(void);
static bool load_current_track(void);
static bool switch_track(bool (*step)(void));

bool AudioPipeline_Init(void) {
    printf("AudioPipeline_Init starting...\n");

    memset(&g_pipeline, 0, sizeof(g_pipeline));

    g_pipeline.config.sample_rate = SAMPLE_RATE;
    g_pipeline.config.bit_depth = 16U;
    g_pipeline.config.gapless_enabled = true;
    g_pipeline.config.crossfade_enabled = false;
    g_pipeline.volume = 100U;

    printf("Initializing audio buffer...\n");
    if (!AudioBuffer_Init()) {
        printf("AudioBuffer_Init failed\n");
        return false;
    }
    printf("Audio buffer initialized\n");

    /* Register the gapless next-track provider so the buffer producer can
     * transparently advance to the next track on EOF without silence. */
    AudioBuffer_SetNextTrackProvider(gapless_next_track_provider, NULL);

    printf("Initializing audio codec...\n");
    if (!AudioCodec_Init(g_pipeline.config.sample_rate, g_pipeline.config.bit_depth)) {
        printf("AudioCodec_Init failed\n");
        return false;
    }
    printf("Audio codec initialized\n");

    printf("Initializing music library with path: %s\n", NUNO_DEFAULT_LIBRARY_PATH);
    if (!MusicLibrary_Init(NUNO_DEFAULT_LIBRARY_PATH)) {
        printf("MusicLibrary_Init failed\n");
        return false;
    }
    printf("Music library initialized\n");

    update_next_track_status();

    set_state(PIPELINE_STATE_STOPPED);
    printf("AudioPipeline_Init completed successfully\n");
    return true;
}

bool AudioPipeline_Play(void) {
    if (g_pipeline.state == PIPELINE_STATE_PLAYING) {
        return true;
    }

    if (!MusicLibrary_GetCurrentTrack()) {
        if (!MusicLibrary_OpenTrack(0U)) {
            return false;
        }
    }

    // Create and set up format decoder for the current track if not already done
    const MusicLibraryTrack* track = MusicLibrary_GetCurrentTrack();
    if (track && !AudioBuffer_GetDecoder()) {  // Check if decoder is already set
        FormatDecoder* decoder = open_decoder_for_current_track();
        if (decoder) {
            uint32_t sample_rate = format_decoder_get_sample_rate(decoder);
            if (sample_rate != 0U && sample_rate != g_pipeline.config.sample_rate) {
                if (!AudioPipeline_ReconfigureFormat(sample_rate, g_pipeline.config.bit_depth)) {
                    format_decoder_destroy(decoder);
                    return false;
                }
            }
            AudioBuffer_SetDecoder(decoder);
        }
    }

    if (!ensure_buffer_ready()) {
        return false;
    }

    if (!AudioCodec_PowerUp()) {
        return false;
    }

    // Ensure audio streaming is (re)started when transitioning to PLAYING.
    // DMA length is AUDIO_BUFFER_SIZE *samples* (uint16_t element count of the
    // buffer), i.e. AUDIO_BUFFER_FRAMES * AUDIO_OUT_CHANNELS. This matches every
    // other DMA_StartTransfer call site in the project.
    (void)DMA_StartTransfer(AudioBuffer_GetBuffer(), AUDIO_BUFFER_SIZE);

    set_state(PIPELINE_STATE_PLAYING);
    return true;
}

bool AudioPipeline_Pause(void) {
    if (g_pipeline.state != PIPELINE_STATE_PLAYING) {
        return true;
    }

    DMA_PauseTransfer();
    AudioBuffer_Pause();
    AudioCodec_PowerDown();

    set_state(PIPELINE_STATE_PAUSED);
    return true;
}

bool AudioPipeline_Stop(void) {
    if (g_pipeline.state == PIPELINE_STATE_STOPPED) {
        return true;
    }

    DMA_StopTransfer();
    AudioBuffer_Flush(false);
    AudioBuffer_ClearDecoder();
    AudioCodec_PowerDown();

    set_state(PIPELINE_STATE_STOPPED);
    g_pipeline.transition_pending = false;
    return true;
}

/*
 * Move through the queue until a track loads, in place of whatever is playing;
 * files that turn out to be damaged are passed over. The output is stopped while
 * the decoder and buffers change hands: on the device it is drained by an
 * interrupt, which must never see a half-replaced buffer.
 */
static bool switch_track(bool (*step)(void)) {
    bool streaming = (g_pipeline.state == PIPELINE_STATE_PLAYING);
    DMA_StopTransfer();

    while (step()) {
        if (load_current_track()) {
            if (!streaming || DMA_StartTransfer(AudioBuffer_GetBuffer(), AUDIO_BUFFER_SIZE)) {
                return true;
            }
            break;
        }
    }
    (void)AudioPipeline_Stop();
    return false;
}

static bool load_current_track(void) {
    update_next_track_status();

    /* Install a decoder for the newly-selected track before refilling, so the
     * buffer plays the new track rather than the stale previous decoder. */
    FormatDecoder* decoder = open_decoder_for_current_track();
    if (!decoder) {
        return false;
    }
    uint32_t sample_rate = format_decoder_get_sample_rate(decoder);
    if (sample_rate != 0U && sample_rate != g_pipeline.config.sample_rate &&
        !AudioPipeline_ReconfigureFormat(sample_rate, g_pipeline.config.bit_depth)) {
        format_decoder_destroy(decoder);
        return false;
    }
    AudioBuffer_SetDecoder(decoder);  // closes/destroys any previous decoder

    return AudioBuffer_Flush(false) && ensure_buffer_ready();
}

bool AudioPipeline_Skip(void) {
    g_pipeline.end_of_playlist = !MusicLibrary_HasNextTrack();
    if (g_pipeline.end_of_playlist) {
        return false; /* the last track plays on */
    }

    g_pipeline.transition_pending = true;
    return switch_track(MusicLibrary_OpenNextTrack);
}

bool AudioPipeline_Previous(void) {
    if (!MusicLibrary_HasPreviousTrack()) {
        return false;
    }

    g_pipeline.transition_pending = true;
    return switch_track(MusicLibrary_OpenPreviousTrack);
}

bool AudioPipeline_PlayList(const MusicList *list, size_t track_index) {
    if (!list || !MusicList_IsPlayable(list) || track_index >= list->count) {
        return false;
    }
    /* The queue must not change under the producer, which steps through it. */
    (void)AudioPipeline_Stop();
    MusicLibrary_SetQueue(list);
    return AudioPipeline_PlayTrack(track_index);
}

bool AudioPipeline_PlayTrack(size_t track_index) {
    if (g_pipeline.state == PIPELINE_STATE_PLAYING) {
        AudioPipeline_Stop();
    }

    printf("Trying to open track %zu...\n", track_index);
    if (!MusicLibrary_OpenTrack(track_index)) {
        printf("Failed to open track %zu\n", track_index);
        return false;
    }
    printf("Successfully opened track %zu\n", track_index);

    // Create and set up format decoder for the track
    const MusicLibraryTrack* track = MusicLibrary_GetCurrentTrack();
    if (track) {
        printf("Track: %s - %s by %s\n", track->title, track->album, track->artist);

        FormatDecoder* decoder = open_decoder_for_current_track();
        if (decoder) {
            printf("Successfully opened decoder\n");
            uint32_t sample_rate = format_decoder_get_sample_rate(decoder);
            if (sample_rate != 0U && sample_rate != g_pipeline.config.sample_rate) {
                if (!AudioPipeline_ReconfigureFormat(sample_rate, g_pipeline.config.bit_depth)) {
                    printf("Failed to reconfigure format\n");
                    format_decoder_destroy(decoder);
                    return false;
                }
            }
            AudioBuffer_SetDecoder(decoder);
        } else {
            printf("Failed to open decoder for current track\n");
            (void)AudioPipeline_Stop();
            return false;
        }
    } else {
        printf("No track found for index %zu\n", track_index);
    }

    update_next_track_status();
    AudioPipeline_ResetEndOfPlaylistFlag();

    if (!AudioBuffer_Flush(true)) {
        printf("Failed to flush audio buffer\n");
        return false;
    }

    return AudioPipeline_Play();
}

bool AudioPipeline_SetVolume(uint8_t volume) {
    if (volume > 100U) {
        volume = 100U;
    }
    /* One place attenuates, never both: the codec when it can (its converter
     * keeps full resolution at low volume), otherwise the buffer producer. */
    g_pipeline.volume = volume;
    if (AudioCodec_HasHardwareVolume()) {
        AudioBuffer_SetVolume(100U);
        return AudioCodec_SetVolume(volume);
    }
    AudioBuffer_SetVolume(volume);
    return true;
}

uint8_t AudioPipeline_GetVolume(void) {
    return g_pipeline.volume;
}

bool AudioPipeline_ConsumeTrackChanged(void) {
    return AudioBuffer_ConsumeTrackChanged();
}

uint32_t AudioPipeline_GetTrackChangeCount(void) {
    return AudioBuffer_GetTrackChangeCount();
}

bool AudioPipeline_Configure(const AudioPipelineConfig *config) {
    if (!config) {
        return false;
    }

    g_pipeline.config = *config;
    configure_codec(config->sample_rate, config->bit_depth);

    /* Reconcile the buffer's fade window with the (boolean) config flag. The
     * config carries no duration, so crossfade_ms remains the source of truth:
     * disabling clears the window; enabling (re)applies whatever ms is set. */
    if (!config->crossfade_enabled) {
        AudioBuffer_SetCrossfadeFrames(0U);
    } else {
        apply_crossfade_frames();
    }

    if (g_pipeline.state == PIPELINE_STATE_PLAYING) {
        ensure_buffer_ready();
    }

    return true;
}

PipelineState AudioPipeline_GetState(void) {
    return g_pipeline.state;
}

void AudioPipeline_HandleUnderrun(void) {
    AudioBuffer_HandleUnderrun();
    set_state(PIPELINE_STATE_TRANSITIONING);
}

void AudioPipeline_HandleEndOfFile(void) {
    /*
     * With gapless enabled the buffer producer advances tracks itself, so this
     * is reached in two cases: the end of the library, or a next track at a
     * different sample rate, which needs the output reconfigured first.
     */
    g_pipeline.transition_pending = false;
    if (switch_track(MusicLibrary_OpenNextTrack)) {
        g_pipeline.end_of_playlist = false;
        set_state(PIPELINE_STATE_PLAYING);
        return;
    }

    (void)AudioPipeline_Stop();
    g_pipeline.end_of_playlist = true;
    if (g_pipeline.playlist_callback) {
        g_pipeline.playlist_callback();
    }
}

void AudioPipeline_RegisterStateCallback(PipelineStateCallback callback) {
    g_pipeline.state_callback = callback;
}

void AudioPipeline_UnregisterStateCallback(void) {
    g_pipeline.state_callback = NULL;
}

void AudioPipeline_ProcessCrossfade(int16_t *buffer, size_t samples) {
    (void)buffer;
    (void)samples;
    /*
     * Crossfade mixing is performed inside the audio buffer producer
     * (AudioBuffer fill path), where the outgoing track's decoded tail is
     * overlap-mixed with the incoming track's head using an equal-power curve.
     * This per-buffer hook is therefore a no-op; it is retained for API
     * compatibility. Use AudioPipeline_SetCrossfade() to enable/configure.
     */
}

/* Convert a crossfade duration in ms to a frame count at the current output
 * sample rate and push it to the buffer producer. Re-applied whenever the
 * duration or sample rate changes so the fade window tracks the active rate. */
static void apply_crossfade_frames(void) {
    uint32_t rate = g_pipeline.config.sample_rate;
    if (rate == 0U) {
        rate = SAMPLE_RATE;
    }
    /* frames = ms * rate / 1000, computed in 64-bit to avoid overflow. */
    uint64_t frames = ((uint64_t)g_pipeline.crossfade_ms * (uint64_t)rate) / 1000ULL;
    AudioBuffer_SetCrossfadeFrames((uint32_t)frames);
}

bool AudioPipeline_SetCrossfade(uint16_t milliseconds) {
    g_pipeline.crossfade_ms = milliseconds;
    g_pipeline.config.crossfade_enabled = (milliseconds > 0U);
    apply_crossfade_frames();
    return true;
}

uint16_t AudioPipeline_GetCrossfade(void) {
    return g_pipeline.crossfade_ms;
}

bool AudioPipeline_Seek(size_t sample_position) {
    bool was_playing = (g_pipeline.state == PIPELINE_STATE_PLAYING);
    if (was_playing) {
        AudioPipeline_Pause();
    }

    if (!AudioBuffer_Seek(sample_position)) {
        return false;
    }

    if (was_playing) {
        return AudioPipeline_Play();
    }
    return true;
}

bool AudioPipeline_ReconfigureFormat(uint32_t new_sample_rate, uint8_t new_bit_depth) {
    g_pipeline.config.sample_rate = new_sample_rate;
    g_pipeline.config.bit_depth = new_bit_depth;
    AudioBuffer_ConfigureSampleRate(new_sample_rate, new_sample_rate);
    AudioBuffer_ConfigureSampleFormat(new_bit_depth, false, true);

    /* The crossfade window is stored in frames; re-derive it from the ms
     * setting so a sample-rate change keeps the same wall-clock fade length. */
    apply_crossfade_frames();

    if (!DMA_Reconfigure(new_sample_rate, new_bit_depth)) {
        return false;
    }

    return AudioCodec_Init(new_sample_rate, new_bit_depth);
}

void AudioPipeline_RegisterEndOfPlaylistCallback(EndOfPlaylistCallback callback) {
    g_pipeline.playlist_callback = callback;
}

void AudioPipeline_UnregisterEndOfPlaylistCallback(void) {
    g_pipeline.playlist_callback = NULL;
}

void AudioPipeline_ResetEndOfPlaylistFlag(void) {
    g_pipeline.end_of_playlist = false;
}

bool AudioPipeline_IsEndOfPlaylistReached(void) {
    return g_pipeline.end_of_playlist;
}

void AudioPipeline_SynchronizeState(void) {
    switch (AudioBuffer_GetState()) {
        case BUFFER_STATE_PLAYING:
            set_state(PIPELINE_STATE_PLAYING);
            break;
        case BUFFER_STATE_READY:
            if (g_pipeline.state == PIPELINE_STATE_PLAYING) {
                set_state(PIPELINE_STATE_TRANSITIONING);
            }
            break;
        case BUFFER_STATE_UNDERRUN:
            AudioPipeline_HandleUnderrun();
            break;
        case BUFFER_STATE_END_OF_STREAM:
            AudioPipeline_HandleEndOfFile();
            break;
        case BUFFER_STATE_EMPTY:
        default:
            break;
    }
}

void AudioPipeline_NotifyTransitionComplete(void) {
    g_pipeline.transition_pending = false;
    set_state(PIPELINE_STATE_PLAYING);
}

void AudioPipeline_NotifyCrossfadeComplete(void) {
    g_pipeline.transition_pending = false;
    set_state(PIPELINE_STATE_PLAYING);
}

static void set_state(PipelineState new_state) {
    PipelineState previous = g_pipeline.state;
    if (previous == new_state) {
        return;
    }
    g_pipeline.state = new_state;
    if (g_pipeline.state_callback) {
        g_pipeline.state_callback(previous, new_state);
    }
}

static bool ensure_buffer_ready(void) {
    BufferState buffer_state = AudioBuffer_GetState();
    if (buffer_state == BUFFER_STATE_EMPTY || buffer_state == BUFFER_STATE_END_OF_STREAM) {
        if (!AudioBuffer_StartPlayback()) {
            return false;
        }
    }
    return true;
}

static void configure_codec(uint32_t sample_rate, uint8_t bit_depth) {
    (void)AudioCodec_Init(sample_rate, bit_depth);
}

static void update_next_track_status(void) {
    bool has_next = MusicLibrary_HasNextTrack();
    size_t remaining = MusicLibrary_GetRemainingTracks();
    AudioBuffer_SetNextTrackAvailability(has_next, remaining);
}

/*
 * Create and open a FormatDecoder for whatever track is currently selected in
 * the music library. Returns NULL on failure (file missing, unknown format).
 * Shared by AudioPipeline_Play / _PlayTrack and the gapless provider so the
 * path-resolution / open logic lives in one place.
 */
static FormatDecoder* open_decoder_for_current_track(void) {
    char path[PATH_MAX];
    if (!MusicLibrary_GetCurrentPath(path, sizeof(path))) {
        return NULL;
    }

    FormatDecoder* decoder = format_decoder_create();
    if (decoder && !format_decoder_open(decoder, path)) {
        printf("Cannot decode %s\n", path);
        format_decoder_destroy(decoder);
        return NULL;
    }
    return decoder;
}

/*
 * Gapless next-track provider, invoked by the audio buffer's producer when the
 * current decoder hits EOF. Advances the music library to the next track and
 * returns an opened decoder for it, or NULL at the end of the library (which
 * lets the buffer drain to end-of-stream cleanly - no infinite loop).
 *
 * Runs on the producer thread, so it must not touch the pipeline state machine.
 * The track change is observable via AudioBuffer_GetTrackChangeCount() /
 * AudioPipeline_ConsumeTrackChanged(); pipeline state is reconciled lazily by
 * AudioPipeline_SynchronizeState().
 */
static FormatDecoder* gapless_next_track_provider(void* user_data) {
    (void)user_data;

    const size_t playing = MusicLibrary_GetCurrentIndex();
    while (MusicLibrary_OpenNextTrack()) {
        FormatDecoder* decoder = open_decoder_for_current_track();
        if (!decoder) {
            continue;  // damaged file: try the one after it
        }

        uint32_t sample_rate = format_decoder_get_sample_rate(decoder);
        if (sample_rate == 0U || sample_rate == g_pipeline.config.sample_rate) {
            update_next_track_status();
            return decoder;
        }

        /* The output runs at one rate at a time. Leave a track with a different
         * one, so this stream ends and AudioPipeline_HandleEndOfFile() can
         * change the rate from the control thread. */
        format_decoder_destroy(decoder);
        break;
    }

    if (MusicLibrary_GetCurrentIndex() != playing) {
        (void)MusicLibrary_OpenTrack(playing);
    }
    return NULL;
}
