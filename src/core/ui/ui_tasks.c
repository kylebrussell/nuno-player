#include "ui_tasks.h"

#include "nuno/audio_buffer.h"
#include "nuno/audio_eq.h"
#include "nuno/audio_pipeline.h"
#include "nuno/display.h"
#include "nuno/music_library.h"
#include "nuno/settings.h"
#include "themes.h"

#include <stdlib.h>
#include <string.h>

#define HOLD_MS          600u  /* a longer press means something else */
#define SCRUB_REPEAT_MS  150u  /* while Next or Previous is held */
#define SCRUB_SETTLE_MS  500u  /* playback follows once the wheel rests */
#define RESTART_SECONDS  3u    /* later than this, Previous starts the song again */
#define VOLUME_STEP      2
#define SLIDER_STEP      5

/* --- Input queue ------------------------------------------------------ */

typedef enum {
    EVENT_PRESS,
    EVENT_RELEASE,
    EVENT_ROTATION,
} EventType;

typedef struct {
    EventType type;
    uint32_t ms;
    uint8_t button;
    int8_t direction;
} Event;

#define QUEUE_SIZE 32u

static struct {
    Event events[QUEUE_SIZE];
    unsigned first;
    unsigned count;
} s_queue;

static void enqueue(Event event) {
    if (s_queue.count < QUEUE_SIZE) {
        s_queue.events[(s_queue.first + s_queue.count++) % QUEUE_SIZE] = event;
    }
}

void handleRotation(int8_t direction, uint32_t now) {
    if (direction != 0) {
        enqueue((Event){ .type = EVENT_ROTATION, .ms = now, .direction = direction });
    }
}

void handleButtonPress(uint8_t button, uint32_t now) {
    enqueue((Event){ .type = EVENT_PRESS, .ms = now, .button = button });
}

void handleButtonRelease(uint8_t button, uint32_t now) {
    enqueue((Event){ .type = EVENT_RELEASE, .ms = now, .button = button });
}

/* --- Settings --------------------------------------------------------- */

static void apply(Setting setting) {
    int value = Settings_Get(setting);
    switch (setting) {
        case SETTING_VOLUME_LIMIT:
            if (Settings_Get(SETTING_VOLUME) <= value) {
                break;
            }
            Settings_Set(SETTING_VOLUME, value);
            value = Settings_Get(SETTING_VOLUME);
            /* fall through */
        case SETTING_VOLUME:
            (void)AudioPipeline_SetVolume((uint8_t)value);
            break;
        case SETTING_SHUFFLE:
            MusicLibrary_SetShuffle((ShuffleMode)value);
            AudioPipeline_QueueChanged();
            break;
        case SETTING_REPEAT:
            MusicLibrary_SetRepeat((RepeatMode)value);
            AudioPipeline_QueueChanged();
            break;
        case SETTING_SOUND_CHECK:
            AudioPipeline_SetSoundCheck(value != 0);
            break;
        case SETTING_EQ:
            AudioEq_Select((size_t)value);
            break;
        case SETTING_COLORS:
            Display_SetTheme(Themes_Get((ColorChoice)value));
            break;
        default: /* the backlight's are read by whoever controls it */
            break;
    }
}

void applySettings(void) {
    for (int i = 0; i < SETTING_COUNT; ++i) {
        apply((Setting)i);
    }
}

static void set(Setting setting, int value) {
    Settings_Set(setting, value);
    apply(setting);
}

/* --- Playing ---------------------------------------------------------- */

bool updateNowPlaying(UIState *state) {
    PlayingTrack now = { .loaded = false };
    const MusicLibraryTrack *track = MusicLibrary_GetCurrentTrack();
    if (track) {
        uint32_t elapsed = AudioBuffer_GetTrackSeconds();
        uint32_t total = track->duration_seconds;
        if (total > 0u && elapsed > total) {
            elapsed = total;
        }
        now.loaded = true;
        now.playing = AudioPipeline_GetState() == PIPELINE_STATE_PLAYING;
        now.song = MusicLibrary_GetCurrentSong();
        now.position = (uint16_t)(MusicLibrary_GetCurrentIndex() + 1u);
        now.count = (uint16_t)MusicLibrary_GetTrackCount();
        now.elapsed = (uint16_t)(elapsed < UINT16_MAX ? elapsed : UINT16_MAX);
        now.total = (uint16_t)(total < UINT16_MAX ? total : UINT16_MAX);
        strncpy(now.title, track->title, sizeof(now.title) - 1u);
        strncpy(now.artist, track->artist, sizeof(now.artist) - 1u);
        strncpy(now.album, track->album, sizeof(now.album) - 1u);
    }

    PlayingTrack *shown = &state->track;
    bool other_song = now.loaded != shown->loaded || now.song != shown->song;
    bool other_state = now.playing != shown->playing;
    bool changed = other_song || other_state || now.position != shown->position ||
                   now.count != shown->count || now.elapsed != shown->elapsed;
    if (!changed) {
        return false;
    }
    bool loaded_before = shown->loaded;
    *shown = now;
    if (other_song) {
        state->scrubbing = false;
    }
    if (now.loaded != loaded_before) {
        refreshMenus(state); /* "Now Playing" comes and goes */
    }
    /* The menus do not show the time. */
    return other_song || other_state || shownMenu(state)->type == MENU_NOW_PLAYING;
}

static void show_playing(UIState *state) {
    (void)updateNowPlaying(state);
    openMenu(state, MENU_NOW_PLAYING);
}

static void play_row(UIState *state, const MusicList *list, size_t row) {
    const MusicList copy = *list; /* opening a menu may replace it */
    if (state->playTrackHandler && state->playTrackHandler(state->playTrackContext, &copy, row)) {
        show_playing(state);
    }
}

static void shuffle_all(UIState *state) {
    MusicList songs = MusicCatalog_List(MUSIC_LIST_SONGS);
    if (songs.count > 0u) {
        set(SETTING_SHUFFLE, SHUFFLE_SONGS);
        play_row(state, &songs, MusicLibrary_Random(songs.count));
    }
}

static bool can_add(const UIState *state) {
    MenuType type = shownMenu(state)->type;
    return type == MENU_LIST || type == MENU_COVER_FLOW;
}

/* The songs behind the chosen row, if it is not one itself. */
static MusicList chosen_songs(const Menu *menu) {
    MusicList list = menu->list;
    /* The first row further down stands for all of them. */
    for (size_t row = menu->selectedIndex; list.count > 0u && !MusicList_IsPlayable(&list); row = 0u) {
        list = MusicList_Open(&list, row);
    }
    return list;
}

static bool add_on_the_go(const Menu *menu) {
    size_t row = menu->selectedIndex;
    MusicList list = chosen_songs(menu);
    if (row >= menu->list.count || list.kind == MUSIC_LIST_ON_THE_GO) {
        return false;
    }
    if (MusicList_IsPlayable(&menu->list)) {
        return MusicCatalog_AddOnTheGo(MusicList_Track(&list, row));
    }
    bool added = false;
    for (size_t i = 0u; i < list.count && MusicCatalog_AddOnTheGo(MusicList_Track(&list, i)); ++i) {
        added = true;
    }
    return added;
}

static void toggle_play(UIState *state) {
    if (AudioPipeline_GetState() == PIPELINE_STATE_PLAYING) {
        (void)AudioPipeline_Pause();
    } else if (state->track.loaded) {
        (void)AudioPipeline_Play();
    } else if (can_add(state)) {
        const Menu *menu = shownMenu(state);
        MusicList songs = chosen_songs(menu);
        play_row(state, &songs, MusicList_IsPlayable(&menu->list) ? menu->selectedIndex : 0u);
    }
    (void)updateNowPlaying(state);
}

/* --- Moving through a song -------------------------------------------- */

static uint32_t s_scrub_ms; /* last step */

static void scrub(UIState *state, int seconds, uint32_t now) {
    if (!state->track.loaded || state->track.total == 0u) {
        return;
    }
    int to = (int)(state->scrubbing ? state->scrubSeconds : state->track.elapsed) + seconds;
    int last = (int)state->track.total - 1;
    state->scrubSeconds = (uint16_t)(to < 0 ? 0 : to > last ? last : to);
    state->scrubbing = true;
    s_scrub_ms = now;
}

static void finish_scrub(UIState *state) {
    if (state->scrubbing) {
        state->scrubbing = false;
        (void)AudioPipeline_SeekSeconds(state->scrubSeconds);
        (void)updateNowPlaying(state);
    }
}

/* A turn of the wheel covers a good part of any song. */
static int scrub_step(const UIState *state) {
    return 1 + state->track.total / 100;
}

/* --- Buttons ---------------------------------------------------------- */

/* The center button, Next and Previous act when let go, unless they were held.
 * In menus where holding the center does nothing it acts at once. */
static struct {
    uint8_t button; /* 0 if none is down */
    uint32_t ms;
    bool held;      /* long enough, and dealt with */
    unsigned repeats;
} s_down;

bool discardInput(void) {
    bool touched = false;
    for (unsigned i = 0u; i < s_queue.count; ++i) {
        touched = touched || s_queue.events[(s_queue.first + i) % QUEUE_SIZE].type != EVENT_RELEASE;
    }
    s_queue.count = 0u;
    s_down.button = 0u;
    return touched;
}

static void choose(UIState *state) {
    Menu *menu = currentMenu(state);
    if (menu->type == MENU_NOW_PLAYING) {
        finish_scrub(state);
        PlayingView last = showsCovers() ? VIEW_COVER : VIEW_SCRUB;
        if (state->track.loaded) {
            state->view = (state->view == last) ? VIEW_PROGRESS : (PlayingView)(state->view + 1);
        }
        return;
    }
    if (menu->type == MENU_SLIDER) {
        goBack(state);
        return;
    }

    MenuRow row = getMenuRow(menu, menu->selectedIndex);
    switch (row.action) {
        case ROW_MENU:
            if (menu->type == MENU_RESET) {
                goBack(state);
            } else {
                openMenu(state, (MenuType)row.target);
            }
            break;
        case ROW_SETTING: {
            Setting setting = (Setting)row.target;
            if (row.opens) {
                openSetting(state, setting);
            } else {
                int value = Settings_Get(setting) + 1;
                set(setting, value > Settings_Highest(setting) ? Settings_Lowest(setting) : value);
            }
            break;
        }
        case ROW_CHOICE:
            set(menu->setting, row.target);
            break;
        case ROW_LIST:
            openList(state, row.text, row.list);
            break;
        case ROW_SONG:
            play_row(state, &menu->list, menu->selectedIndex);
            break;
        case ROW_SHUFFLE_SONGS:
            shuffle_all(state);
            break;
        case ROW_CLEAR_LIST:
            MusicCatalog_ClearOnTheGo();
            refreshMenus(state);
            break;
        case ROW_RESET:
            Settings_Reset();
            applySettings();
            goBack(state);
            break;
        case ROW_NOTHING:
            break;
    }
}

static void press(UIState *state, uint8_t button, uint32_t now) {
    MusicLibrary_StirRandom(now);
    switch (button) {
        case BUTTON_PLAY:
            toggle_play(state);
            return;
        case BUTTON_CENTER:
            if (!can_add(state)) {
                choose(state);
                return;
            }
            break;
        case BUTTON_MENU:
            goBack(state);
            break;
        default: /* Next and Previous */
            if (!state->track.loaded) {
                return;
            }
            break;
    }
    s_down.button = button;
    s_down.ms = now;
    s_down.held = false;
    s_down.repeats = 0u;
}

static void release(UIState *state, uint8_t button) {
    if (button != s_down.button) {
        return;
    }
    s_down.button = 0u;
    if (button == BUTTON_CENTER) {
        if (!s_down.held && can_add(state)) {
            choose(state);
        }
        return;
    }
    if (button != BUTTON_NEXT && button != BUTTON_PREV) {
        return;
    }
    if (s_down.held) {
        finish_scrub(state);
        return;
    }
    state->scrubbing = false;
    if (button == BUTTON_NEXT) {
        (void)AudioPipeline_Skip();
    } else if (state->track.elapsed > RESTART_SECONDS || !AudioPipeline_Previous()) {
        (void)AudioPipeline_SeekSeconds(0u);
    }
    show_playing(state);
}

/* True if a button has been down for long enough to do something more. */
static bool hold(UIState *state, uint32_t now) {
    /* A poll time just before the press is stale. A real clock wrap still
     * gives a small positive elapsed time. */
    uint32_t elapsed = now - s_down.ms;
    if (s_down.button == 0u || elapsed > INT32_MAX || elapsed < HOLD_MS) {
        return false;
    }
    bool first = !s_down.held;
    s_down.held = true;
    switch (s_down.button) {
        case BUTTON_CENTER:
            if (first && can_add(state) && add_on_the_go(shownMenu(state))) {
                state->flashMs = now;
                refreshMenus(state);
                return true;
            }
            return false;
        case BUTTON_MENU:
            if (first) {
                goToMainMenu(state);
            }
            return first;
        case BUTTON_NEXT:
        case BUTTON_PREV: {
            if (!first && now - s_scrub_ms < SCRUB_REPEAT_MS) {
                return false;
            }
            openMenu(state, MENU_NOW_PLAYING);
            s_scrub_ms = now;
            int step = 1 + (int)(s_down.repeats++ / 8u); /* faster and faster */
            scrub(state, (s_down.button == BUTTON_NEXT) ? step : -step, now);
            return true;
        }
        default:
            return false;
    }
}

/* --- Wheel ------------------------------------------------------------ */

/* A long list needs more than one row per step. As long as the wheel keeps
 * turning the same way, the steps grow, up to a fiftieth of the list. */
#define SCROLL_STREAK_MS    120u /* a longer pause starts again at one row */
#define SCROLL_STREAK_STEPS 12   /* steps before each doubling */

static int rows_to_scroll(const Menu *menu, int8_t direction, uint32_t now) {
    static uint32_t last_ms;
    static int streak;
    if (now - last_ms > SCROLL_STREAK_MS || (streak > 0) != (direction > 0)) {
        streak = 0;
    }
    last_ms = now;
    streak += (direction > 0) ? 1 : -1;

    int limit = menu->itemCount / 50;
    int rows = 1;
    for (int steps = abs(streak); steps > SCROLL_STREAK_STEPS && rows < limit; steps -= SCROLL_STREAK_STEPS) {
        rows *= 2;
    }
    if (rows > limit && limit > 0) {
        rows = limit;
    }
    return (direction > 0) ? rows : -rows;
}

static bool rotate(UIState *state, int8_t direction, uint32_t now) {
    Menu *menu = currentMenu(state);
    int sign = (direction > 0) ? 1 : -1;
    if (menu->type == MENU_NOW_PLAYING) {
        if (state->view == VIEW_SCRUB) {
            scrub(state, sign * scrub_step(state), now);
            return true;
        }
        int volume = Settings_Get(SETTING_VOLUME) + sign * VOLUME_STEP;
        int limit = Settings_Get(SETTING_VOLUME_LIMIT);
        set(SETTING_VOLUME, volume > limit ? limit : volume);
        state->volumeMs = now ? now : 1u;
        return true;
    }
    if (menu->type == MENU_SLIDER) {
        set(menu->setting, Settings_Get(menu->setting) + sign * SLIDER_STEP);
        return true;
    }

    uint16_t before = menu->selectedIndex;
    int rows = rows_to_scroll(menu, direction, now);
    scrollBy(state, rows);
    if (abs(rows) > 1) {
        state->fastScrollMs = now;
    }
    return menu->selectedIndex != before;
}

/* ---------------------------------------------------------------------- */

bool processUIEvents(UIState *state, uint32_t now) {
    bool changed = false;

    /* Gapless playback goes on to the next track by itself. */
    bool other_track = AudioPipeline_ConsumeTrackChanged();

    /* The stream ran dry: either the queue is finished, or the next track needs a
     * different sample rate and could not be joined on seamlessly. */
    if (AudioPipeline_GetState() == PIPELINE_STATE_PLAYING &&
        AudioBuffer_GetState() == BUFFER_STATE_END_OF_STREAM) {
        AudioPipeline_HandleEndOfFile();
        other_track = true;
    }
    if (other_track) {
        changed |= updateNowPlaying(state);
    }

    while (s_queue.count > 0u) {
        Event event = s_queue.events[s_queue.first];
        s_queue.first = (s_queue.first + 1u) % QUEUE_SIZE;
        s_queue.count--;
        if (event.type == EVENT_ROTATION) {
            changed |= rotate(state, event.direction, event.ms);
        } else if (event.type == EVENT_PRESS) {
            press(state, event.button, event.ms);
            changed = true;
        } else {
            changed |= hold(state, event.ms); /* if it was down longer than between two calls */
            release(state, event.button);
            changed = true;
        }
    }

    changed |= hold(state, now);
    if (state->scrubbing && s_down.button == 0u && now - s_scrub_ms >= SCRUB_SETTLE_MS) {
        finish_scrub(state);
        changed = true;
    }
    return changed;
}
