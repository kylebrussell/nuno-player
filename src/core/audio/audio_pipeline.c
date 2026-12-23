#include "nuno/audio_pipeline.h"

#include "nuno/audio_buffer.h"
#include "nuno/dma.h"
#include "nuno/audio_codec.h"
#include "nuno/format_decoder.h"
#include "nuno/music_library.h"
#include "nuno/platform.h"

#include <math.h>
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
    bool format_ready;
    bool end_of_playlist;
    bool transition_pending;
    uint16_t crossfade_ms;  // requested crossfade duration; 0 == disabled
    uint8_t volume;         // what the user set, wherever it is applied
    bool sound_check;       // play every track at about the same loudness
} AudioPipelineContext;

static AudioPipelineContext g_pipeline;

static void set_state(PipelineState new_state);
static bool ensure_buffer_ready(void);
static void update_next_track_status(void);
static FormatDecoder* open_decoder_for_current_track(void);
static FormatDecoder* gapless_next_track_provider(void* user_data);
static bool apply_crossfade_frames(void);
static bool load_current_track(bool reset_stats);
static bool switch_track(bool (*first)(void), bool (*step)(void));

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
    g_pipeline.format_ready = true;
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

static bool start_output(void) {
    if (!AudioCodec_PowerUp()) {
        g_pipeline.format_ready = false;
        return false;
    }
    return DMA_StartTransfer(AudioBuffer_GetBuffer(), AUDIO_BUFFER_SIZE);
}

static bool power_down(void) {
    if (!AudioCodec_PowerDown()) {
        /* The codec may now be held in reset. Reinitialize even on resume. */
        g_pipeline.format_ready = false;
        return false;
    }
    return true;
}

bool AudioPipeline_Play(void) {
    if (g_pipeline.state == PIPELINE_STATE_PLAYING) {
        return true;
    }

    if (!MusicLibrary_GetCurrentTrack() && !MusicLibrary_OpenTrack(0U)) {
        return false;
    }

    /* A failed selection can leave the library file open. Never let Play
     * treat its compressed bytes as a raw PCM input. */
    bool ready = AudioBuffer_GetDecoder() ? ensure_buffer_ready() : load_current_track(true);
    if (!ready || !start_output()) {
        (void)AudioPipeline_Stop();
        return false;
    }

    set_state(PIPELINE_STATE_PLAYING);
    return true;
}

bool AudioPipeline_Pause(void) {
    if (g_pipeline.state != PIPELINE_STATE_PLAYING) {
        return true;
    }

    DMA_PauseTransfer();
    AudioBuffer_Pause();
    bool ok = power_down();
    set_state(PIPELINE_STATE_PAUSED);
    return ok;
}

bool AudioPipeline_Stop(void) {
    /* Next/Previous can preload a track while stopped. Release its decoder
     * and pending refills before a card handoff or a new selection. */
    if (g_pipeline.state == PIPELINE_STATE_STOPPED && !AudioBuffer_GetDecoder()) {
        return true;
    }

    DMA_StopTransfer();
    AudioBuffer_Flush(false);
    AudioBuffer_ClearDecoder();
    bool ok = power_down();

    set_state(PIPELINE_STATE_STOPPED);
    g_pipeline.transition_pending = false;
    return ok;
}

/*
 * Move through the queue until a track loads, in place of whatever is playing;
 * files that turn out to be damaged are passed over, once each. The output is stopped while
 * the decoder and buffers change hands: on the device it is drained by an
 * interrupt, which must never see a half-replaced buffer.
 */
static bool switch_track(bool (*first)(void), bool (*step)(void)) {
    bool streaming = (g_pipeline.state == PIPELINE_STATE_PLAYING);
    DMA_StopTransfer();

    bool opened = first();
    for (size_t left = MusicLibrary_GetTrackCount(); opened && left > 0U; --left) {
        if (load_current_track(false)) {
            if (!streaming || start_output()) {
                return true;
            }
            break;
        }
        opened = step();
    }
    (void)AudioPipeline_Stop();
    return false;
}

static bool load_current_track(bool reset_stats) {
    update_next_track_status();

    FormatDecoder* decoder = open_decoder_for_current_track();
    if (!decoder) {
        return false;
    }
    if (!AudioBuffer_SetDecoder(decoder)) {
        format_decoder_destroy(decoder);
        return false;
    }

    return AudioBuffer_Flush(reset_stats) && ensure_buffer_ready();
}

bool AudioPipeline_Skip(void) {
    g_pipeline.end_of_playlist = !MusicLibrary_HasNextTrack();
    if (g_pipeline.end_of_playlist) {
        return false; /* the last track plays on */
    }

    g_pipeline.transition_pending = true;
    return switch_track(MusicLibrary_OpenNextTrack, MusicLibrary_OpenNextTrack);
}

bool AudioPipeline_Previous(void) {
    if (!MusicLibrary_HasPreviousTrack()) {
        return false;
    }

    g_pipeline.transition_pending = true;
    return switch_track(MusicLibrary_OpenPreviousTrack, MusicLibrary_OpenPreviousTrack);
}

bool AudioPipeline_PlayList(const MusicList *list, size_t track_index) {
    if (!list || !MusicList_IsPlayable(list) || track_index >= list->count) {
        return false;
    }
    /* The queue must not change under the producer, which steps through it. */
    (void)AudioPipeline_Stop();
    return AudioPipeline_PlayTrack(MusicLibrary_SetQueue(list, track_index));
}

bool AudioPipeline_CueList(const MusicList *list, size_t track_index, uint32_t seconds) {
    (void)AudioPipeline_Stop();
    size_t index = MusicLibrary_SetQueue(list, track_index);
    if (!MusicLibrary_OpenTrack(index) || !load_current_track(true) ||
        !AudioPipeline_SeekSeconds(seconds)) {
        (void)AudioPipeline_Stop();
        return false;
    }
    AudioPipeline_ResetEndOfPlaylistFlag();
    set_state(PIPELINE_STATE_PAUSED);
    return true;
}

bool AudioPipeline_PlayTrack(size_t track_index) {
    /* Playback has stopped even if the codec did not shut down cleanly. That is
     * repaired when the output starts again, so it need not cost the user a try. */
    (void)AudioPipeline_Stop();
    if (!MusicLibrary_OpenTrack(track_index)) {
        return false;
    }
    AudioPipeline_ResetEndOfPlaylistFlag();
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

/* The factor for one track. Its gain never makes the loudest sample clip. */
static float track_gain(void) {
    const MusicLibraryTrack *track = MusicLibrary_GetCurrentTrack();
    return (g_pipeline.sound_check && track) ? powf(10.0f, track->gain_db / 20.0f) : 1.0f;
}

void AudioPipeline_SetSoundCheck(bool enabled) {
    g_pipeline.sound_check = enabled;
    if (AudioBuffer_GetDecoder()) {
        format_decoder_set_gain(AudioBuffer_GetDecoder(), track_gain());
    }
}

void AudioPipeline_QueueChanged(void) {
    update_next_track_status();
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

    if (!g_pipeline.format_ready || config->sample_rate != g_pipeline.config.sample_rate ||
        config->bit_depth != g_pipeline.config.bit_depth) {
        /* A loaded track owns the output format. Reconfiguring its DMA here
         * would stop playback and leave the queued samples at the old rate. */
        if (AudioBuffer_GetDecoder() ||
            !AudioPipeline_ReconfigureFormat(config->sample_rate, config->bit_depth)) {
            return false;
        }
    }
    g_pipeline.config = *config;

    /* Reconcile the buffer's fade window with the (boolean) config flag. The
     * config carries no duration, so crossfade_ms remains the source of truth:
     * disabling clears the window; enabling (re)applies whatever ms is set. */
    if (!config->crossfade_enabled) {
        (void)AudioBuffer_SetCrossfadeFrames(0U);
    } else {
        (void)apply_crossfade_frames();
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
    if (switch_track(MusicLibrary_OpenFollowingTrack, MusicLibrary_OpenNextTrack)) {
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
static bool apply_crossfade_frames(void) {
    uint32_t rate = g_pipeline.config.sample_rate;
    if (rate == 0U) {
        rate = SAMPLE_RATE;
    }
    /* frames = ms * rate / 1000, computed in 64-bit to avoid overflow. */
    uint64_t frames = ((uint64_t)g_pipeline.crossfade_ms * (uint64_t)rate) / 1000ULL;
    return AudioBuffer_SetCrossfadeFrames((uint32_t)frames);
}

bool AudioPipeline_SetCrossfade(uint16_t milliseconds) {
    g_pipeline.crossfade_ms = milliseconds;
    g_pipeline.config.crossfade_enabled = (milliseconds > 0U);
    return apply_crossfade_frames();
}

uint16_t AudioPipeline_GetCrossfade(void) {
    return g_pipeline.crossfade_ms;
}

bool AudioPipeline_Seek(size_t sample_position) {
    if (!AudioBuffer_GetDecoder()) {
        return false;
    }
    bool was_playing = (g_pipeline.state == PIPELINE_STATE_PLAYING);
    if (was_playing && !AudioPipeline_Pause()) {
        return false;
    }

    if (!AudioBuffer_Seek(sample_position)) {
        return false;
    }

    /* Pause preserves the read offset. The freshly primed stream starts
     * at zero, including when the user sought while already paused. */
    DMA_StopTransfer();
    if (was_playing) {
        return AudioPipeline_Play();
    }
    return true;
}

bool AudioPipeline_SeekSeconds(uint32_t seconds) {
    return AudioPipeline_Seek((size_t)seconds * g_pipeline.config.sample_rate);
}

bool AudioPipeline_ReconfigureFormat(uint32_t new_sample_rate, uint8_t new_bit_depth) {
    /* DMA may already have changed when the codec rejects a rate. Retry
     * both sides on the next track, even if it uses the last good rate. */
    g_pipeline.format_ready = false;
    if (!DMA_Reconfigure(new_sample_rate, new_bit_depth) ||
        !AudioCodec_Init(new_sample_rate, new_bit_depth)) {
        return false;
    }

    g_pipeline.format_ready = true;
    g_pipeline.config.sample_rate = new_sample_rate;
    g_pipeline.config.bit_depth = new_bit_depth;
    AudioBuffer_ConfigureSampleRate(new_sample_rate, new_sample_rate);
    AudioBuffer_ConfigureSampleFormat(new_bit_depth, false, true);

    /* The crossfade window is stored in frames; re-derive it from the ms
     * setting so a sample-rate change keeps the same wall-clock fade length. */
    (void)apply_crossfade_frames();

    return true;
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
    FormatDecoder *decoder = AudioBuffer_GetDecoder();
    if (!decoder) {
        return false;
    }
    uint32_t rate = format_decoder_get_sample_rate(decoder);
    if ((!g_pipeline.format_ready || rate != g_pipeline.config.sample_rate) &&
        !AudioPipeline_ReconfigureFormat(rate, g_pipeline.config.bit_depth)) {
        return false;
    }
    BufferState buffer_state = AudioBuffer_GetState();
    if (buffer_state == BUFFER_STATE_EMPTY || buffer_state == BUFFER_STATE_END_OF_STREAM) {
        if (!AudioBuffer_StartPlayback()) {
            return false;
        }
    }
    return true;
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
    if (decoder) {
        format_decoder_set_gain(decoder, track_gain());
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
    bool opened = MusicLibrary_OpenFollowingTrack();
    for (size_t left = MusicLibrary_GetTrackCount(); opened && left > 0U; --left) {
        FormatDecoder* decoder = open_decoder_for_current_track();
        if (!decoder) {
            opened = MusicLibrary_OpenNextTrack();  // damaged file: try the one after it
            continue;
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
