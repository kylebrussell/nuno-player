#include "platform/sim/audio_controller.h"

#include "nuno/audio_buffer.h"
#include "nuno/audio_pipeline.h"
#include "nuno/audio_task.h"
#include "nuno/dma.h"
#include "nuno/music_library.h"
#include "playing_memory.h"
#include "ui_tasks.h"

#include <stdio.h>

static bool g_audio_initialised = false;

bool SimAudio_Init(void) {
    printf("SimAudio_Init called\n");
    if (g_audio_initialised) {
        printf("Audio already initialized\n");
        return true;
    }

    printf("Initializing audio pipeline...\n");
    if (!AudioPipeline_Init()) {
        printf("AudioPipeline_Init failed\n");
        return false;
    }

    printf("Initializing DMA/audio backend...\n");
    if (!DMA_Init()) {
        printf("DMA_Init failed\n");
        return false;
    }

    printf("Audio pipeline initialized successfully\n");
    g_audio_initialised = true;
    return true;
}

void SimAudio_LoadLibrary(UIState *state, const char *music_path) {
    if (music_path && !MusicLibrary_Init(music_path)) {
        fprintf(stderr, "Cannot use music folder '%s'.\n", music_path);
    }
    (void)MusicLibrary_Rescan(NULL, NULL);
    printf("Music: %zu tracks in %s\n", MusicCatalog_TrackCount(), MusicLibrary_GetRoot());
    /* Init resets shuffle and repeat. Restore them before rebuilding the queue. */
    applySettings();
    libraryChanged(state);
    PlayingMemory_Restore();
}

void SimAudio_UpdateUI(UIState *state, uint32_t now) {
    /* A gapless advance replaces both the current song and its decoder.
     * Keep commands and the snapshot for this frame together. */
    AudioTask_Lock();
    processUIEvents(state, now);
    (void)updateNowPlaying(state);
    AudioTask_Unlock();
}

bool SimAudio_PlayTrack(void *context, const MusicList *list, size_t row) {
    (void)context;

    if (!g_audio_initialised) {
        if (!SimAudio_Init()) {
            return false;
        }
    }

    return AudioPipeline_PlayList(list, row);
}

void SimAudio_Shutdown(void) {
    if (!g_audio_initialised) {
        return;
    }

    AudioTask_Lock();
    AudioPipeline_Stop();
    AudioTask_Unlock();

    // Stop the audio device + join the producer thread BEFORE resetting the
    // buffer, so the producer is no longer in fill_buffer() when g_buffer is
    // cleared by AudioBuffer_Cleanup().
    extern void platform_audio_cleanup(void);
    platform_audio_cleanup();

    AudioBuffer_Cleanup();

    g_audio_initialised = false;
}
