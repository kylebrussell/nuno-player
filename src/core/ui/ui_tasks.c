#include "ui_tasks.h"
#include "ui_state.h"
#include "menu_renderer.h"

#include "nuno/audio_pipeline.h"
#include "nuno/music_library.h"
#include "nuno/audio_buffer.h"
#include "nuno/dma.h"

#include <stdlib.h>
#include <string.h>

typedef enum {
    UI_EVENT_BUTTON,
    UI_EVENT_ROTATION
} UIEventType;

typedef struct {
    UIEventType type;
    uint32_t timestamp;
    union {
        struct {
            uint8_t button;
        } button;
        struct {
            int8_t delta;
        } rotation;
    } data;
} UIEvent;

#define UI_EVENT_QUEUE_CAPACITY 32

static struct {
    UIEvent events[UI_EVENT_QUEUE_CAPACITY];
    uint8_t head;
    uint8_t tail;
} eventQueue = {0};

static void enqueueEvent(UIEvent event) {
    uint8_t nextHead = (uint8_t)((eventQueue.head + 1) % UI_EVENT_QUEUE_CAPACITY);
    if (nextHead == eventQueue.tail) {
        eventQueue.tail = (uint8_t)((eventQueue.tail + 1) % UI_EVENT_QUEUE_CAPACITY);
    }
    eventQueue.events[eventQueue.head] = event;
    eventQueue.head = nextHead;
}

static bool dequeueEvent(UIEvent *event) {
    if (eventQueue.head == eventQueue.tail) {
        return false;
    }
    *event = eventQueue.events[eventQueue.tail];
    eventQueue.tail = (uint8_t)((eventQueue.tail + 1) % UI_EVENT_QUEUE_CAPACITY);
    return true;
}

static bool applyButtonEvent(UIState *state, uint8_t button) {
    if (!state) {
        return false;
    }

    bool changed = false;
    switch (button) {
        case BUTTON_CENTER: {
            MenuType previousMenu = state->currentMenuType;
            uint8_t previousDepth = state->navigationDepth;
            selectMenuItem(state);
            changed = (state->currentMenuType != previousMenu) ||
                      (state->navigationDepth != previousDepth);
            break;
        }
        case BUTTON_MENU: {
            MenuType previousMenu = state->currentMenuType;
            uint8_t previousDepth = state->navigationDepth;
            goBack(state);
            changed = (state->currentMenuType != previousMenu) ||
                      (state->navigationDepth != previousDepth);
            break;
        }
        case BUTTON_PLAY: {
            PipelineState pipelineState = AudioPipeline_GetState();
            if (pipelineState == PIPELINE_STATE_PLAYING) {
                if (AudioPipeline_Pause()) {
                    state->isPlaying = false;
                    changed = true;
                }
            } else {
                if (AudioPipeline_Play()) {
                    state->isPlaying = true;
                    changed = true;
                }
            }
            break;
        }
        case BUTTON_NEXT: {
            bool skipped = AudioPipeline_Skip();
            if (skipped) {
                (void)updateNowPlaying(state);
            }
            navigateToMenu(state, MENU_NOW_PLAYING);
            changed = true;
            break;
        }
        case BUTTON_PREV: {
            bool went_prev = AudioPipeline_Previous();
            if (went_prev) {
                (void)updateNowPlaying(state);
            }
            navigateToMenu(state, MENU_NOW_PLAYING);
            changed = true;
            break;
        }
        default:
            break;
    }
    return changed;
}

/* A long list needs more than one row per step. As long as the wheel keeps
 * turning the same way, the steps grow, up to a fiftieth of the list. */
#define SCROLL_STREAK_MS    120U  /* a longer pause starts again at one row */
#define SCROLL_STREAK_STEPS 12    /* steps before each doubling */

static int scrollRows(const UIState *state, int8_t direction, uint32_t timestamp) {
    static uint32_t lastTimestamp;
    static int streak;
    if (timestamp - lastTimestamp > SCROLL_STREAK_MS || (streak > 0) != (direction > 0)) {
        streak = 0;
    }
    lastTimestamp = timestamp;
    streak += (direction > 0) ? 1 : -1;

    int limit = state->currentMenu.itemCount / 50;
    int rows = 1;
    for (int steps = abs(streak); steps > SCROLL_STREAK_STEPS && rows < limit; steps -= SCROLL_STREAK_STEPS) {
        rows *= 2;
    }
    if (rows > limit && limit > 0) {
        rows = limit;
    }
    return (direction > 0) ? rows : -rows;
}

static bool applyRotationEvent(UIState *state, int8_t direction, uint32_t timestamp) {
    if (!state || direction == 0) {
        return false;
    }

    // In Now Playing the wheel adjusts volume (classic iPod behavior) rather
    // than scrolling a list. Clockwise (direction > 0) raises volume.
    if (state->currentMenuType == MENU_NOW_PLAYING) {
        int delta = (direction > 0) ? 5 : -5;
        int next = (int)state->volume + delta;
        if (next < 0) next = 0;
        if (next > 100) next = 100;
        if ((uint8_t)next == state->volume) {
            return false;
        }
        AudioPipeline_SetVolume((uint8_t)next);
        updateVolume(state, (uint8_t)next);
        return true;
    }

    uint16_t previousIndex = state->currentMenu.selectedIndex;
    uint16_t previousOffset = state->currentMenu.scrollOffset;

    scrollBy(state, scrollRows(state, direction, timestamp));

    bool changed = (state->currentMenu.selectedIndex != previousIndex) ||
                   (state->currentMenu.scrollOffset != previousOffset);

    if (changed) {
        float targetOffset = (float)(state->currentMenu.scrollOffset * ITEM_HEIGHT);
        MenuRenderer_StartScroll(targetOffset, timestamp);
    }

    return changed;
}

bool processUIEvents(UIState* state, uint32_t currentTime) {
    if (!state) {
        return false;
    }

    bool changed = false;

    // Gapless playback advances the library on the audio thread; reflect the
    // new track in the UI when the pipeline signals a transition.
    bool trackChanged = AudioPipeline_ConsumeTrackChanged();

    // The stream ran dry: either the library is finished, or the next track
    // needs a different sample rate and could not be joined on seamlessly.
    if (AudioPipeline_GetState() == PIPELINE_STATE_PLAYING &&
        AudioBuffer_GetState() == BUFFER_STATE_END_OF_STREAM) {
        AudioPipeline_HandleEndOfFile();
        trackChanged = true;
    }

    if (trackChanged) {
        (void)updateNowPlaying(state);
        changed = true;
    }

    UIEvent event;
    while (dequeueEvent(&event)) {
        switch (event.type) {
            case UI_EVENT_BUTTON:
                changed |= applyButtonEvent(state, event.data.button.button);
                break;
            case UI_EVENT_ROTATION:
                changed |= applyRotationEvent(state, event.data.rotation.delta, event.timestamp);
                break;
            default:
                break;
        }
    }

    (void)currentTime;
    return changed;
}

void updatePlaybackInfo(UIState* state,
                        uint16_t currentTime,
                        uint16_t totalTime,
                        bool isPlaying) {
    if (!state) {
        return;
    }

    bool timeChanged = (state->currentTrackTime != currentTime) ||
                       (state->totalTrackTime != totalTime);
    bool playStateChanged = (state->isPlaying != isPlaying);

    state->currentTrackTime = currentTime;
    state->totalTrackTime = totalTime;
    state->isPlaying = isPlaying;

    // Refresh Now Playing view if displaying and something changed
    if ((timeChanged || playStateChanged) && state->currentMenuType == MENU_NOW_PLAYING) {
        refreshNowPlayingView(state);
    }
}

void updateTrackInfo(UIState* state,
                     const char* trackTitle,
                     const char* artistName,
                     const char* albumName) {
    if (!state) {
        return;
    }

    if (trackTitle) {
        strncpy(state->currentTrackTitle, trackTitle, MAX_TITLE_LENGTH - 1);
        state->currentTrackTitle[MAX_TITLE_LENGTH - 1] = '\0';
    }

    if (artistName) {
        strncpy(state->currentArtist, artistName, MAX_TITLE_LENGTH - 1);
        state->currentArtist[MAX_TITLE_LENGTH - 1] = '\0';
    }

    if (albumName) {
        strncpy(state->currentAlbum, albumName, MAX_TITLE_LENGTH - 1);
        state->currentAlbum[MAX_TITLE_LENGTH - 1] = '\0';
    }

    // Refresh Now Playing view if currently displayed
    if (state->currentMenuType == MENU_NOW_PLAYING) {
        refreshNowPlayingView(state);
    }
}

bool updateNowPlaying(UIState* state) {
    const MusicLibraryTrack *track = MusicLibrary_GetCurrentTrack();
    if (!state || !track) {
        return false;
    }

    bool playing = AudioPipeline_GetState() == PIPELINE_STATE_PLAYING;
    uint32_t elapsed = AudioBuffer_GetTrackSeconds();
    uint16_t seconds = (uint16_t)(elapsed < UINT16_MAX ? elapsed : UINT16_MAX);
    uint16_t total = (uint16_t)track->duration_seconds;
    bool newTrack = strncmp(state->currentTrackTitle, track->title, MAX_TITLE_LENGTH - 1) != 0 ||
                    strncmp(state->currentArtist, track->artist, MAX_TITLE_LENGTH - 1) != 0 ||
                    strncmp(state->currentAlbum, track->album, MAX_TITLE_LENGTH - 1) != 0;
    if (!newTrack && seconds == state->currentTrackTime && total == state->totalTrackTime &&
        playing == state->isPlaying) {
        return false;
    }
    if (newTrack) {
        updateTrackInfo(state, track->title, track->artist, track->album);
    }
    updatePlaybackInfo(state, seconds, total, playing);
    return true;
}

void updateVolume(UIState* state, uint8_t volume) {
    if (!state) {
        return;
    }

    bool volumeChanged = (state->volume != volume);
    state->volume = volume;

    // Refresh Now Playing view if displaying and volume changed
    if (volumeChanged && state->currentMenuType == MENU_NOW_PLAYING) {
        refreshNowPlayingView(state);
    }
}

void handleRotation(UIState* state, int8_t direction, uint32_t currentTime) {
    (void)state;
    if (direction == 0) {
        return;
    }

    UIEvent event = {
        .type = UI_EVENT_ROTATION,
        .timestamp = currentTime
    };
    event.data.rotation.delta = direction;
    enqueueEvent(event);
}

void handleButtonPress(UIState* state, uint8_t button, uint32_t currentTime) {
    (void)state;
    UIEvent event = {
        .type = UI_EVENT_BUTTON,
        .timestamp = currentTime
    };
    event.data.button.button = button;
    enqueueEvent(event);
}
