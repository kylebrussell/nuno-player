#include "artwork.h"
#include "menu_renderer.h"
#include "playing_memory.h"
#include "ui_state.h"
#include "ui_tasks.h"

#include "nuno/audio_buffer.h"
#include "nuno/audio_codec.h"
#include "nuno/audio_pipeline.h"
#include "nuno/display.h"
#include "nuno/display_fb.h"
#include "nuno/dma.h"
#include "nuno/music_library.h"
#include "nuno/settings.h"
#include "nuno/storage.h"
#include "unity.h"

#include <ftw.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define COVERS "nuno_test_covers"

/* The menus, their screens and the real playback behind them, without a DAC. */

static bool s_streaming;
bool DMA_Init(void) { return true; }
bool DMA_Reconfigure(uint32_t rate, uint8_t bits) { (void)rate; (void)bits; return true; }
bool DMA_StartTransfer(void *data, size_t len) { (void)data; (void)len; return s_streaming = true; }
void DMA_StopTransfer(void) { s_streaming = false; }
void DMA_PauseTransfer(void) { s_streaming = false; }
bool AudioCodec_Init(uint32_t rate, uint8_t bits) { (void)rate; (void)bits; return true; }
bool AudioCodec_PowerUp(void) { return true; }
bool AudioCodec_PowerDown(void) { return true; }
bool AudioCodec_SetVolume(uint8_t percent) { (void)percent; return true; }
bool AudioCodec_HasHardwareVolume(void) { return false; }
uint32_t platform_get_time_ms(void) { return 0; }
static int s_delays;
void platform_delay_ms(uint32_t ms) { (void)ms; s_delays++; (void)Artwork_Work(); }

static uint8_t s_stored[STORAGE_COUNT][STORAGE_MAX_BYTES];
static size_t s_stored_size[STORAGE_COUNT];
bool Storage_Load(StoragePlace place, void *data, size_t size) {
    if (size != s_stored_size[place]) return false;
    memcpy(data, s_stored[place], size);
    return true;
}
bool Storage_Save(StoragePlace place, const void *data, size_t size) {
    memcpy(s_stored[place], data, size);
    s_stored_size[place] = size;
    return true;
}

static UIState s_ui;
static uint32_t s_now;
static int s_flushes;

static void count_flush(const uint16_t *pixels) { s_flushes += (pixels == DisplayFb_GetPixels()); }
static void wake(void) {}

static bool play(void *context, const MusicList *list, size_t row) {
    (void)context;
    return AudioPipeline_PlayList(list, row);
}

/* A frame every 20 ms. */
static void run(uint32_t ms) {
    for (uint32_t end = s_now + ms; s_now < end; s_now += 20u) {
        (void)processUIEvents(&s_ui, s_now);
        (void)updateNowPlaying(&s_ui);
        MenuRenderer_Render(&s_ui, s_now);
    }
}
static void hold(uint8_t button, uint32_t ms) {
    handleButtonPress(button, s_now);
    run(ms);
    handleButtonRelease(button, s_now);
    run(1000);
}
static void press(uint8_t button) { hold(button, 40); }
static void turn(int steps) {
    for (int i = abs(steps); i > 0; --i) {
        handleRotation(steps > 0 ? 1 : -1, s_now);
        run(200);
    }
}
static const char *title(void) { return shownMenu(&s_ui)->title; }
static const char *chosen(void) {
    const Menu *menu = shownMenu(&s_ui);
    return getMenuRow(menu, menu->selectedIndex).text;
}
/* Go to a row by its name and press the center button. */
static void open_row(const char *name) {
    turn(-shownMenu(&s_ui)->selectedIndex);
    for (int i = 0; strcmp(chosen(), name) != 0; ++i) {
        TEST_ASSERT_LESS_THAN_MESSAGE(shownMenu(&s_ui)->itemCount, i, name);
        turn(1);
    }
    press(BUTTON_CENTER);
}
static void play_samples(void) {
    TEST_ASSERT_TRUE(MusicLibrary_Init(NUNO_SAMPLE_MUSIC));
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    libraryChanged(&s_ui);
}

static int remove_entry(const char *path, const struct stat *info, int type, struct FTW *walk) {
    (void)info; (void)type; (void)walk;
    return remove(path);
}

void setUp(void) {
    (void)nftw(COVERS, remove_entry, 8, FTW_DEPTH | FTW_PHYS);
    s_now = 5000u;
    memset(s_stored_size, 0, sizeof(s_stored_size));
    TEST_ASSERT_TRUE(Display_Init(NunoMini_GetProfile()));
    TEST_ASSERT_TRUE(AudioPipeline_Init());
    AudioBuffer_SetProducerWake(wake);
    initUIState(&s_ui);
    MenuRenderer_Init();
    Settings_Load();
    applySettings();
    UIState_SetPlaybackHandler(&s_ui, play, NULL);
    DisplayFb_SetFlush(count_flush);
    s_flushes = 0;
}
void tearDown(void) {
    DisplayFb_SetFlush(NULL);
    Artwork_Stop();
    AudioPipeline_Stop();
    AudioBuffer_Cleanup();
    MusicLibrary_Clear();
    (void)nftw(COVERS, remove_entry, 8, FTW_DEPTH | FTW_PHYS);
}

static uint16_t pixel(int x, int y) { return DisplayFb_GetPixels()[y * 280 + x]; }
static int green(int x, int y) { return (pixel(x, y) >> 5) & 63; }

/* --- What is drawn ---------------------------------------------------- */

/* Text and icons are drawn in near-black, white or not at all; backgrounds are
 * light or blue. Anything dark in a cut-off corner is lost content. */
static void assert_corners_clear(void) {
    /* The shell can hide this many rows; only backgrounds may be there. */
    const int hidden = NunoMini_GetProfile()->metrics.edgeInset;
    for (int y = 0; y < 240; ++y) {
        if (y >= hidden && y < 240 - hidden) continue;
        for (int x = 0; x < 280; ++x) {
            TEST_ASSERT_TRUE_MESSAGE(green(x, y) > 20, "content behind the shell");
        }
    }

    const int radius = NunoMini_GetProfile()->screen.cornerRadius;
    for (int y = 0; y < 240; ++y) {
        int from_edge = y < 120 ? y : 239 - y;
        if (from_edge >= radius) continue;
        float dy = (float)(radius - from_edge) - 0.5f;
        int inset = radius - (int)sqrtf((float)(radius * radius) - dy * dy);
        for (int x = 0; x < inset; ++x) {
            TEST_ASSERT_TRUE_MESSAGE(green(x, y) > 20, "content under the left corner");
            TEST_ASSERT_TRUE_MESSAGE(green(279 - x, y) > 20, "content under the right corner");
            if (y >= NunoMini_GetProfile()->metrics.titleBarHeight) { /* the title bar itself starts out white */
                TEST_ASSERT_TRUE_MESSAGE(pixel(x, y) != 0xFFFF && pixel(279 - x, y) != 0xFFFF,
                                         "selected text under a corner");
            }
        }
    }
}

static void test_menus_stay_clear_of_the_corners(void) {
    MenuRenderer_Render(&s_ui, s_now);
    TEST_ASSERT_EQUAL(1, s_flushes);
    TEST_ASSERT_FALSE(MenuRenderer_IsAnimating());
    assert_corners_clear();

    open_row("Settings");
    const Menu *menu = shownMenu(&s_ui);
    TEST_ASSERT_GREATER_THAN(visibleRows(), menu->itemCount);
    for (int i = 1; i < menu->itemCount; ++i) {
        turn(1);
        run(1000);
        TEST_ASSERT_FALSE(MenuRenderer_IsAnimating());
        TEST_ASSERT_EQUAL(i, menu->selectedIndex);
        TEST_ASSERT_TRUE(i >= menu->scrollOffset && i < menu->scrollOffset + visibleRows());
        assert_corners_clear();
    }
    TEST_ASSERT_EQUAL(menu->itemCount - visibleRows(), menu->scrollOffset);

    static const Setting others[] = { SETTING_VOLUME_LIMIT, SETTING_BACKLIGHT_TIMER, SETTING_EQ };
    for (size_t i = 0; i < sizeof(others) / sizeof(others[0]); ++i) {
        openSetting(&s_ui, others[i]);
        run(1000);
        assert_corners_clear();
        press(BUTTON_MENU);
    }
}

/* Halfway through, the old menu is still there on one side. */
static void test_menus_slide(void) {
    run(1000);
    uint16_t before[280];
    const int row = 50 + 36 + 18; /* the middle of the second one */
    memcpy(before, &DisplayFb_GetPixels()[row * 280], sizeof(before));
    openMenu(&s_ui, MENU_MUSIC);
    MenuRenderer_Render(&s_ui, s_now += 20u);
    TEST_ASSERT_TRUE(MenuRenderer_IsAnimating());
    MenuRenderer_Render(&s_ui, s_now += 40u);
    int moved = -1;
    for (int dx = 1; dx < 280 && moved < 0; ++dx) {
        if (memcmp(before + dx, &DisplayFb_GetPixels()[row * 280], (size_t)(280 - dx) * 2u) == 0) moved = dx;
    }
    TEST_ASSERT_TRUE_MESSAGE(moved > 10 && moved < 270, "the old menu moves out to the left");
    run(400);
    TEST_ASSERT_FALSE(MenuRenderer_IsAnimating());

    /* Every one of these frames shows the slide going on, not jumping back. */
    goBack(&s_ui);
    int last = -1;
    for (int i = 0; i < 20; ++i) {
        MenuRenderer_Render(&s_ui, s_now += 20u);
        int at = 280;
        while (memcmp(&DisplayFb_GetPixels()[row * 280], before + 280 - at, (size_t)at * 2u) != 0) at--;
        TEST_ASSERT_GREATER_OR_EQUAL(last, at);
        last = at;
    }
    TEST_ASSERT_EQUAL_MEMORY(before, &DisplayFb_GetPixels()[row * 280], sizeof(before));
}

static void test_messages(void) {
    static const char *const shared[] = { "Connected", "", "Eject before", "unplugging" };
    static const char *const reading[] = { "Reading music", "10000 of 10000" };
    MenuRenderer_RenderMessage(shared, 4u);
    assert_corners_clear();
    MenuRenderer_RenderMessage(reading, 2u);
    assert_corners_clear();
    TEST_ASSERT_LESS_THAN(280 - 2 * 20, Display_MeasureText(reading[1]));

    /* A single line is centred, give or take the space below the letters. */
    static const char *const one[] = { "Battery empty" };
    MenuRenderer_RenderMessage(one, 1u);
    int first = 240, last = -1;
    for (int y = 0; y < 240; ++y) {
        for (int x = 0; x < 280; ++x) {
            if (green(x, y) < 20) {
                if (y < first) first = y;
                last = y;
            }
        }
    }
    TEST_ASSERT_INT_WITHIN(3, 120, (first + last + 1) / 2);
}

static void test_drawing_is_clipped(void) {
    Display_Clear();
    Display_FillRect(-50, -50, 1000, 1000, COLOR_ROLE_FOREGROUND);
    Display_DrawText("clipped", 270, 235, COLOR_ROLE_BACKGROUND);
    Display_DrawText("clipped", -10, -5, COLOR_ROLE_BACKGROUND);
    Display_DrawImage(NULL, 200, 200, 220);
    Display_DrawImage(NULL, -200, -200, 220);
    DisplayCover cover = { -300.0f, 700.0f, 500.0f, 90.0f, 200, 100, 200 };
    Display_DrawCover(NULL, &cover);

    /* Nested ones only ever get smaller, and move with the origin. */
    Display_Clear();
    DisplayClip whole = Display_Clip(100, 100, 50, 50);
    Display_SetOrigin(10, 0);
    DisplayClip outer = Display_Clip(0, 120, 100, 100); /* 10 to 110 across */
    Display_FillRect(-1000, -1000, 5000, 5000, COLOR_ROLE_FOREGROUND);
    Display_Unclip(outer);
    Display_Unclip(whole);
    Display_Update();
    int dark = 0;
    for (int y = 0; y < 240; ++y) {
        for (int x = 0; x < 280; ++x) {
            bool inside = x >= 100 && x < 110 && y >= 120 && y < 150;
            TEST_ASSERT_EQUAL(inside, green(x, y) < 20);
            dark += inside;
        }
    }
    TEST_ASSERT_EQUAL(300, dark);
}

static void test_colors(void) {
    open_row("Settings");
    uint16_t modern = pixel(140, 238);
    open_row("Colors");
    uint16_t classic = pixel(140, 238);
    open_row("Colors");
    uint16_t dark = pixel(140, 238);
    TEST_ASSERT_TRUE(modern != classic && classic != dark && green(140, 238) < 20);
    open_row("Colors");
    TEST_ASSERT_EQUAL_HEX16(modern, pixel(140, 238));
}

/* --- Finding music ---------------------------------------------------- */

static void test_browsing_and_playing(void) {
    TEST_ASSERT_EQUAL_STRING("nuno", title());
    open_row("Music"); /* with nothing on the card */
    open_row("Songs");
    TEST_ASSERT_EQUAL_STRING("No Music", chosen());
    press(BUTTON_CENTER);
    hold(BUTTON_CENTER, 1000);
    press(BUTTON_PLAY);
    press(BUTTON_NEXT);
    TEST_ASSERT_EQUAL_STRING("Songs", title());

    play_samples();
    TEST_ASSERT_EQUAL_STRING("Music", title());
    open_row("Albums");
    assert_corners_clear();
    press(BUTTON_CENTER);
    TEST_ASSERT_TRUE(MusicList_IsPlayable(&shownMenu(&s_ui)->list));
    turn(1);
    assert_corners_clear();
    char song[TRACK_TEXT_SIZE];
    snprintf(song, sizeof(song), "%s", chosen());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING("Now Playing", title());
    TEST_ASSERT_TRUE(s_streaming && s_ui.track.loaded && s_ui.track.playing);
    TEST_ASSERT_EQUAL_STRING(song, s_ui.track.title);
    TEST_ASSERT_EQUAL(2, s_ui.track.position);
    TEST_ASSERT_TRUE(s_ui.track.total > 60);
    TEST_ASSERT_FALSE(updateNowPlaying(&s_ui)); /* nothing new: no redraw */
    assert_corners_clear();

    /* The way back passes through the same places, with the same rows. */
    press(BUTTON_MENU);
    TEST_ASSERT_EQUAL(1, shownMenu(&s_ui)->selectedIndex);
    press(BUTTON_MENU);
    TEST_ASSERT_EQUAL_STRING("Albums", title());
    hold(BUTTON_MENU, 1000);
    TEST_ASSERT_EQUAL_STRING("nuno", title());
    open_row("Now Playing");
    TEST_ASSERT_EQUAL_STRING(song, s_ui.track.title);
    press(BUTTON_MENU);
    open_row("Music");
    open_row("Artists");

    AudioPipeline_Stop();
    MusicLibrary_Clear(); /* the card was taken out */
    libraryChanged(&s_ui);
    TEST_ASSERT_EQUAL_STRING("Music", title());
    TEST_ASSERT_EQUAL_STRING("Artists", chosen());
    press(BUTTON_MENU);
    for (int i = 0; i < 10; ++i) turn(1);
    TEST_ASSERT_EQUAL_STRING("Shuffle Songs", chosen()); /* no Now Playing below it */
}

static void test_play_starts_the_chosen_row(void) {
    play_samples();
    open_row("Music");
    open_row("Artists");
    press(BUTTON_PLAY);
    TEST_ASSERT_EQUAL_STRING("Now Playing", title());
    TEST_ASSERT_TRUE(s_ui.track.playing);
    TEST_ASSERT_EQUAL(1, s_ui.track.position);
    press(BUTTON_PLAY);
    TEST_ASSERT_FALSE(s_ui.track.playing);
    press(BUTTON_PLAY);
    TEST_ASSERT_TRUE(s_ui.track.playing);
}

/* The simulated iPods list what each of them had. */
static void assert_main_menu(const char *const *expected, int count) {
    initUIState(&s_ui);
    TEST_ASSERT_EQUAL(count, shownMenu(&s_ui)->itemCount);
    for (int i = 0; i < count; ++i) {
        TEST_ASSERT_EQUAL_STRING(expected[i], getMenuRow(shownMenu(&s_ui), (uint16_t)i).text);
    }
}

static void test_main_menu_of_each_player(void) {
    static const char *const ours[] = { "Music", "Cover Flow", "Settings", "Shuffle Songs" };
    static const char *const mini[] = { "Music", "Extras", "Settings", "Shuffle Songs" };
    static const char *const video[] = { "Music", "Cover Flow", "Photos", "Videos", "Extras",
                                         "Settings", "Shuffle Songs" };
    assert_main_menu(ours, 4);
    DeviceProfile other = *NunoMini_GetProfile();
    other.features.photos = other.features.videos = other.features.extras = true;
    TEST_ASSERT_TRUE(Display_Init(&other));
    assert_main_menu(video, 7);
    open_row("Photos"); /* there is nothing behind it */
    TEST_ASSERT_EQUAL_STRING("Photos", chosen());
    open_row("Extras");
    TEST_ASSERT_EQUAL_STRING("Clock", chosen());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING("Extras", title());
    other.features.photos = other.features.videos = false;
    other.screen.colorModel = DISPLAY_COLOR_MONO_1BIT;
    TEST_ASSERT_TRUE(Display_Init(&other));
    assert_main_menu(mini, 4);
}

static void test_shuffle_songs(void) {
    play_samples();
    open_row("Shuffle Songs");
    TEST_ASSERT_TRUE(s_ui.track.playing);
    TEST_ASSERT_EQUAL(1, s_ui.track.position);
    TEST_ASSERT_EQUAL(4, s_ui.track.count);
    TEST_ASSERT_EQUAL(SHUFFLE_SONGS, Settings_Get(SETTING_SHUFFLE));
    unsigned seen = 0;
    for (int i = 0; i < 4; ++i) {
        seen |= 1u << s_ui.track.song;
        press(BUTTON_NEXT);
    }
    TEST_ASSERT_EQUAL_HEX(0xF, seen); /* each of them once */
}

static void test_press_queued_after_clock_sample_is_a_tap(void) {
    play_samples();
    open_row("Music");
    open_row("Songs");
    /* The input task posted a press while the UI waited for the audio lock. */
    handleButtonPress(BUTTON_CENTER, s_now + 1u);
    processUIEvents(&s_ui, s_now);
    handleButtonRelease(BUTTON_CENTER, s_now + 41u);
    processUIEvents(&s_ui, s_now + 42u);
    TEST_ASSERT_EQUAL(0, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
    TEST_ASSERT_TRUE(s_ui.track.playing);
}

static void test_hold_across_clock_wrap(void) {
    play_samples();
    open_row("Music");
    open_row("Songs");
    handleButtonPress(BUTTON_CENTER, UINT32_MAX - 300u);
    processUIEvents(&s_ui, 299u); /* 600 ms later */
    handleButtonRelease(BUTTON_CENTER, 300u);
    processUIEvents(&s_ui, 301u);
    TEST_ASSERT_EQUAL(1, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
    TEST_ASSERT_FALSE(s_ui.track.playing);
}

static void test_on_the_go(void) {
    play_samples();
    open_row("Music");
    open_row("Playlists");
    open_row("On-The-Go");
    TEST_ASSERT_EQUAL_STRING("Hold center on a song", chosen());
    hold(BUTTON_MENU, 1000);
    open_row("Music");
    open_row("Songs");
    turn(1);
    char song[TRACK_TEXT_SIZE];
    snprintf(song, sizeof(song), "%s", chosen());
    hold(BUTTON_CENTER, 1000);
    TEST_ASSERT_EQUAL_STRING("Songs", title()); /* and does not play it too */
    TEST_ASSERT_FALSE(s_ui.track.loaded);
    press(BUTTON_MENU);
    open_row("Albums");
    hold(BUTTON_CENTER, 1000); /* all of the first one */
    size_t added = MusicList_Open(&shownMenu(&s_ui)->list, 0).count;
    press(BUTTON_MENU);
    turn(-10);
    open_row("Playlists");
    open_row("On-The-Go");
    TEST_ASSERT_EQUAL(1 + added + 1, shownMenu(&s_ui)->itemCount);
    TEST_ASSERT_EQUAL_STRING(song, chosen());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING(song, s_ui.track.title);
    TEST_ASSERT_EQUAL(1 + added, s_ui.track.count);
    press(BUTTON_MENU);
    open_row("Clear Playlist");
    TEST_ASSERT_EQUAL_STRING("Hold center on a song", chosen());
    TEST_ASSERT_EQUAL(0, shownMenu(&s_ui)->selectedIndex);
}

/* Turning the wheel steadily crosses a long list in a few turns; single steps
 * and short lists still move one row at a time. */
static void test_scrolling_speeds_up(void) {
    openMenu(&s_ui, MENU_SETTINGS);
    Menu *menu = currentMenu(&s_ui);
    menu->itemCount = 5000;
    int steps = 0;
    for (; menu->selectedIndex < 4999 && steps < 1000; ++steps) {
        handleRotation(1, s_now += 20);
        processUIEvents(&s_ui, s_now);
        if (steps < 10) TEST_ASSERT_EQUAL(steps + 1, menu->selectedIndex);
    }
    TEST_ASSERT_TRUE(steps < 200);
    TEST_ASSERT_EQUAL(s_now, s_ui.fastScrollMs);
    handleRotation(-1, s_now += 20);
    processUIEvents(&s_ui, s_now);
    TEST_ASSERT_EQUAL(4998, menu->selectedIndex);

    menu->itemCount = 40;
    menu->selectedIndex = 0;
    for (int i = 1; i < 40; ++i) {
        handleRotation(1, s_now += 20);
        processUIEvents(&s_ui, s_now);
        TEST_ASSERT_EQUAL(i, menu->selectedIndex);
    }
}

/* --- Now Playing ------------------------------------------------------ */

static void start_song(void) {
    play_samples();
    open_row("Music");
    open_row("Songs");
    press(BUTTON_CENTER);
    TEST_ASSERT_TRUE(s_ui.track.playing && s_ui.track.total > 100);
}

static void test_scrubbing(void) {
    start_song();
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL(VIEW_SCRUB, s_ui.view);
    handleRotation(1, s_now);
    run(20);
    handleRotation(1, s_now);
    run(200);
    int step = 1 + s_ui.track.total / 100;
    TEST_ASSERT_TRUE(s_ui.scrubbing);
    TEST_ASSERT_EQUAL(2 * step, s_ui.scrubSeconds);
    TEST_ASSERT_EQUAL(0, s_ui.track.elapsed); /* not yet */
    run(500);
    TEST_ASSERT_FALSE(s_ui.scrubbing);
    TEST_ASSERT_INT_WITHIN(1, 2 * step, s_ui.track.elapsed);
    TEST_ASSERT_TRUE(s_ui.track.playing);
    turn(-30);
    run(1000);
    TEST_ASSERT_EQUAL(0, s_ui.track.elapsed);
    assert_corners_clear();

    /* Holding Next does the same, and stays in this song. */
    size_t song = s_ui.track.song;
    hold(BUTTON_NEXT, 3000);
    TEST_ASSERT_EQUAL(song, s_ui.track.song);
    TEST_ASSERT_GREATER_THAN(10, s_ui.track.elapsed);
    TEST_ASSERT_LESS_THAN(60, s_ui.track.elapsed);
    int elapsed = s_ui.track.elapsed;
    hold(BUTTON_PREV, 1000);
    TEST_ASSERT_LESS_THAN(elapsed, s_ui.track.elapsed);
    TEST_ASSERT_EQUAL(song, s_ui.track.song);

    /* Previous goes to the start, and from there to the song before. */
    press(BUTTON_PREV);
    TEST_ASSERT_EQUAL(0, s_ui.track.elapsed);
    TEST_ASSERT_EQUAL(song, s_ui.track.song);
    press(BUTTON_NEXT);
    TEST_ASSERT_EQUAL(2, s_ui.track.position);
    press(BUTTON_PREV);
    TEST_ASSERT_EQUAL(1, s_ui.track.position);
    press(BUTTON_PREV); /* nothing before it */
    TEST_ASSERT_EQUAL(1, s_ui.track.position);
    TEST_ASSERT_TRUE(s_ui.track.playing);
}

static void test_volume_and_its_limit(void) {
    start_song();
    int volume = Settings_Get(SETTING_VOLUME);
    turn(3);
    TEST_ASSERT_EQUAL(volume + 6, AudioPipeline_GetVolume());
    hold(BUTTON_MENU, 1000);
    open_row("Settings");
    open_row("Volume Limit");
    turn(-9); /* 5 % each */
    TEST_ASSERT_EQUAL(55, Settings_Get(SETTING_VOLUME_LIMIT));
    TEST_ASSERT_EQUAL(55, AudioPipeline_GetVolume());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING("Settings", title());
    hold(BUTTON_MENU, 1000);
    open_row("Now Playing");
    turn(5);
    TEST_ASSERT_EQUAL(55, AudioPipeline_GetVolume());
    assert_corners_clear();
}

/* --- Settings --------------------------------------------------------- */

static void test_settings(void) {
    open_row("Settings");
    open_row("Repeat");
    TEST_ASSERT_EQUAL(REPEAT_ONE, MusicLibrary_GetRepeat());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL(REPEAT_ALL, MusicLibrary_GetRepeat());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL(REPEAT_OFF, MusicLibrary_GetRepeat());
    press(BUTTON_CENTER);
    open_row("Backlight Timer");
    TEST_ASSERT_EQUAL_STRING("15 Seconds", chosen());
    open_row("Always On");
    TEST_ASSERT_TRUE(getMenuRow(shownMenu(&s_ui), shownMenu(&s_ui)->selectedIndex).checked);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, Settings_BacklightMs());

    TEST_ASSERT_TRUE(Settings_Changed());
    Settings_Save();
    TEST_ASSERT_FALSE(Settings_Changed());
    Settings_Reset();
    TEST_ASSERT_EQUAL_UINT32(15000, Settings_BacklightMs());
    Settings_Load();
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, Settings_BacklightMs());
    TEST_ASSERT_EQUAL(REPEAT_ONE, Settings_Get(SETTING_REPEAT));

    /* Whatever is stored, the values stay in range. */
    memset(s_stored[STORAGE_SETTINGS] + 1, 0xFF, s_stored_size[STORAGE_SETTINGS] - 1);
    Settings_Load();
    for (int i = 0; i < SETTING_COUNT; ++i) {
        TEST_ASSERT_EQUAL(Settings_Highest((Setting)i), Settings_Get((Setting)i));
        TEST_ASSERT_NOT_NULL(Settings_Name((Setting)i));
    }
    s_stored[STORAGE_SETTINGS][0] ^= 0x55; /* from another version */
    Settings_Load();
    TEST_ASSERT_EQUAL(REPEAT_OFF, Settings_Get(SETTING_REPEAT));

    Settings_Set(SETTING_REPEAT, REPEAT_ALL);
    press(BUTTON_MENU);
    open_row("Reset All Settings");
    TEST_ASSERT_EQUAL_STRING("Cancel", chosen());
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING("Settings", title());
    TEST_ASSERT_EQUAL(REPEAT_ALL, Settings_Get(SETTING_REPEAT));
    press(BUTTON_CENTER);
    open_row("Reset");
    TEST_ASSERT_EQUAL_STRING("Settings", title());
    TEST_ASSERT_EQUAL(REPEAT_OFF, MusicLibrary_GetRepeat());
}

/* --- Going on after a power-off --------------------------------------- */

static void power_off_and_on(void) {
    PlayingMemory_Save();
    AudioPipeline_Stop();
    MusicLibrary_Clear();
    libraryChanged(&s_ui);
    PlayingMemory_Save(); /* there is nothing to save, so this must not */
    play_samples();
    TEST_ASSERT_EQUAL(0, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
    PlayingMemory_Restore();
    (void)updateNowPlaying(&s_ui);
}

static void play_and_clear_on_the_go(void) {
    play_samples();
    for (size_t i = 0; i < 3; ++i) {
        TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(i));
    }
    MusicList list = MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
    TEST_ASSERT_TRUE(AudioPipeline_PlayList(&list, 0));
    MusicCatalog_ClearOnTheGo();
}

static void test_restore_after_clearing_on_the_go(void) {
    play_and_clear_on_the_go();
    power_off_and_on();
    TEST_ASSERT_EQUAL(0, MusicCatalog_List(MUSIC_LIST_ON_THE_GO).count);
    TEST_ASSERT_EQUAL(MUSIC_LIST_TRACKS, MusicLibrary_GetQueueSource().kind);
    TEST_ASSERT_EQUAL_UINT(MusicCatalog_TrackCount(), MusicLibrary_GetTrackCount());
    TEST_ASSERT_EQUAL_UINT(0, MusicLibrary_GetCurrentSong());
    TEST_ASSERT_TRUE(MusicLibrary_OpenNextTrack());
    TEST_ASSERT_EQUAL_UINT(1, MusicLibrary_GetCurrentSong());
}

static void test_restore_uses_the_current_on_the_go_length(void) {
    play_and_clear_on_the_go();
    TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(0));
    TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(2));
    power_off_and_on();
    TEST_ASSERT_EQUAL(MUSIC_LIST_ON_THE_GO, MusicLibrary_GetQueueSource().kind);
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetTrackCount());
    TEST_ASSERT_EQUAL_UINT(0, MusicLibrary_GetCurrentSong());
    TEST_ASSERT_TRUE(MusicLibrary_OpenNextTrack());
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetCurrentSong());
    TEST_ASSERT_FALSE(MusicLibrary_OpenNextTrack());
}

static void test_going_on_where_it_stopped(void) {
    PlayingMemory_Restore(); /* never saved */
    TEST_ASSERT_NULL(MusicLibrary_GetCurrentTrack());
    start_song();
    TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(2));
    TEST_ASSERT_TRUE(MusicCatalog_AddOnTheGo(0));
    press(BUTTON_NEXT);
    press(BUTTON_CENTER);
    turn(10);
    run(1000);
    PlayingTrack before = s_ui.track;
    TEST_ASSERT_GREATER_THAN(10, before.elapsed);

    power_off_and_on();
    TEST_ASSERT_TRUE(s_ui.track.loaded);
    TEST_ASSERT_FALSE(s_ui.track.playing || s_streaming);
    TEST_ASSERT_EQUAL_STRING(before.title, s_ui.track.title);
    TEST_ASSERT_EQUAL(before.position, s_ui.track.position);
    TEST_ASSERT_EQUAL(before.count, s_ui.track.count);
    TEST_ASSERT_INT_WITHIN(1, before.elapsed, s_ui.track.elapsed);
    MusicList picked = MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
    TEST_ASSERT_EQUAL(2, picked.count);
    TEST_ASSERT_EQUAL(2, MusicList_Track(&picked, 0));
    TEST_ASSERT_EQUAL(0, MusicList_Track(&picked, 1));
    press(BUTTON_PLAY);
    TEST_ASSERT_TRUE(s_ui.track.playing && s_streaming);
    TEST_ASSERT_INT_WITHIN(1, before.elapsed, s_ui.track.elapsed);

    /* With shuffle the order is new, but not the song. */
    Settings_Set(SETTING_SHUFFLE, SHUFFLE_SONGS);
    applySettings();
    power_off_and_on();
    TEST_ASSERT_EQUAL_STRING(before.title, s_ui.track.title);
    TEST_ASSERT_EQUAL(before.count, s_ui.track.count);

    /* Damage must be harmless. */
    PlayingMemory_Save();
    for (size_t i = 0; i < 40; ++i) {
        uint8_t kept = s_stored[STORAGE_PLAYING][i];
        s_stored[STORAGE_PLAYING][i] = 0xFF;
        play_samples();
        PlayingMemory_Restore();
        s_stored[STORAGE_PLAYING][i] = kept;
    }
}

/* --- Covers ----------------------------------------------------------- */

/* A plain grey picture, 16 pixels each way. Nobody checks its checksums. */
static void write_cover(const char *path, uint8_t grey) {
    uint8_t rows[16 * 17], png[400] = "\x89PNG\r\n\x1a\n\0\0\0\x0DIHDR\0\0\0\x10\0\0\0\x10\x08\0\0\0\0";
    size_t size = 33;
    for (size_t i = 0; i < sizeof(rows); ++i) rows[i] = (i % 17) ? grey : 0;
    static const uint8_t head[] = { 0, 0, 1, 27, 'I', 'D', 'A', 'T', 0x78, 1, 1, 16, 1, 0xEF, 0xFE };
    memcpy(png + size, head, sizeof(head));
    memcpy(png + size + sizeof(head), rows, sizeof(rows));
    size += sizeof(head) + sizeof(rows) + 8;
    memcpy(png + size, "\0\0\0\0IEND\0\0\0", 12);
    FILE *file = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL(file);
    fwrite(png, 1, size + 12, file);
    fclose(file);
}

/* Albums of one song each; every third one has no cover. */
static void make_albums(int count) {
    char path[100], sample[1024];
    TEST_ASSERT_TRUE(MusicLibrary_Init(NUNO_SAMPLE_MUSIC));
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_TRUE(MusicLibrary_GetSongPath(0, sample, sizeof(sample)));
    const char *suffix = strrchr(sample, '.');
    TEST_ASSERT_EQUAL(0, mkdir(COVERS, 0755));
    for (int i = 0; i < count; ++i) {
        snprintf(path, sizeof(path), COVERS "/%02d", i);
        TEST_ASSERT_EQUAL(0, mkdir(path, 0755));
        snprintf(path, sizeof(path), COVERS "/%02d/song%s", i, suffix);
        FILE *from = fopen(sample, "rb"), *to = fopen(path, "wb");
        char data[4096];
        TEST_ASSERT_TRUE(from && to);
        fseek(from, 400000, SEEK_SET); /* past its tags, so each folder is an album */
        for (int block = 0; block < 25; ++block) fwrite(data, 1, fread(data, 1, sizeof(data), from), to);
        fclose(from);
        fclose(to);
        snprintf(path, sizeof(path), COVERS "/%02d/cover.png", i);
        if (i % 3 != 2) write_cover(path, (uint8_t)(8 * i));
    }
    TEST_ASSERT_TRUE(MusicLibrary_Init(COVERS));
    TEST_ASSERT_TRUE(MusicLibrary_Rescan(NULL, NULL));
    TEST_ASSERT_EQUAL(count, MusicCatalog_List(MUSIC_LIST_COVERS).count);
    libraryChanged(&s_ui);
}

static void assert_cover(Artwork art, int album) {
    TEST_ASSERT_EQUAL(album % 3 == 2 ? ARTWORK_NONE : ARTWORK_READY, art.state);
    if (art.state == ARTWORK_READY) {
        const int pixels = art.image.size * art.image.size;
        TEST_ASSERT_INT_WITHIN(1, 8 * album / 8, art.image.pixels[0] >> 11);
        TEST_ASSERT_INT_WITHIN(1, 8 * album / 8, art.image.pixels[pixels - 1] >> 11);
    }
}

static void test_covers_are_loaded_in_order_of_need(void) {
    make_albums(20);
    for (int first = 0; first + 7 <= 20; ++first) {
        int frames = 0;
        for (bool all = false; !all; ++frames) {
            TEST_ASSERT_LESS_THAN(10, frames);
            all = true;
            for (int i = first; i < first + 7; ++i) {
                Artwork art = Artwork_Get((size_t)i);
                if (art.state == ARTWORK_LOADING) all = false; else assert_cover(art, i);
            }
            Artwork_EndFrame();
            (void)Artwork_Work();
        }
        TEST_ASSERT_LESS_OR_EQUAL(first == 0 ? 8 : 2, frames); /* the others were kept */
    }
    TEST_ASSERT_TRUE(Artwork_TakeNews());
    TEST_ASSERT_FALSE(Artwork_TakeNews());

    /* A large one shares the memory, but not with those in use. */
    for (int i = 0; i < 4; ++i) {
        (void)Artwork_GetLarge(4);
        (void)Artwork_Get(4);
        (void)Artwork_Get(6);
        Artwork_EndFrame();
        (void)Artwork_Work();
    }
    assert_cover(Artwork_GetLarge(4), 4);
    TEST_ASSERT_EQUAL(ARTWORK_LARGE_SIZE, Artwork_GetLarge(4).image.size);
    assert_cover(Artwork_Get(4), 4);
    assert_cover(Artwork_Get(6), 6);
    assert_cover(Artwork_GetLarge(4), 4);
}

static int s_wakes;
static void count_wake(void) { s_wakes++; }

static void test_covers_no_longer_wanted_are_given_up(void) {
    make_albums(6);
    s_wakes = 0;
    Artwork_SetWake(count_wake);
    (void)Artwork_Get(0);
    Artwork_EndFrame();
    TEST_ASSERT_EQUAL(1, s_wakes);
    TEST_ASSERT_TRUE(Artwork_IsBusy());
    (void)Artwork_Get(1); /* before the worker had a chance */
    Artwork_EndFrame();
    TEST_ASSERT_TRUE(Artwork_Work());
    TEST_ASSERT_EQUAL(ARTWORK_LOADING, Artwork_Get(0).state);
    Artwork_EndFrame();
    TEST_ASSERT_TRUE(Artwork_IsBusy());

    s_delays = 0;
    Artwork_Stop(); /* waits for the worker, which platform_delay_ms() runs here */
    TEST_ASSERT_EQUAL(1, s_delays);
    TEST_ASSERT_FALSE(Artwork_IsBusy());
    TEST_ASSERT_FALSE(Artwork_Work());
    TEST_ASSERT_FALSE(Artwork_TakeNews());
    Artwork_SetWake(NULL);
}

static void test_cover_flow(void) {
    make_albums(12);
    openCoverFlow(&s_ui);
    for (int i = 0; i < 12; ++i) {
        while (Artwork_Work()) run(20);
        turn(1);
    }
    TEST_ASSERT_EQUAL(11, shownMenu(&s_ui)->selectedIndex);
    turn(-1);
    while (Artwork_Work()) run(20);
    run(1000);
    TEST_ASSERT_FALSE(MenuRenderer_IsAnimating());
    TEST_ASSERT_INT_WITHIN(1, 10, pixel(140, 100) >> 11); /* its cover, in the middle */
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING("10", title());
    press(BUTTON_CENTER);
    TEST_ASSERT_TRUE(s_ui.track.playing);
    press(BUTTON_CENTER);
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL(VIEW_COVER, s_ui.view);
    while (Artwork_Work()) run(20);
    TEST_ASSERT_INT_WITHIN(1, 10, pixel(35, 15) >> 11);
    TEST_ASSERT_INT_WITHIN(1, 10, pixel(244, 224) >> 11);
    hold(BUTTON_MENU, 1000);
    openCoverFlow(&s_ui);
    TEST_ASSERT_EQUAL(10, shownMenu(&s_ui)->selectedIndex); /* at what is playing */
}

/* --- The disc dock's screen --- */

static uint32_t frame_sum(void) {
    uint32_t sum = 2166136261u;
    for (int i = 0; i < DISPLAY_WIDTH * DISPLAY_HEIGHT; i++) sum = (sum ^ DisplayFb_GetPixels()[i]) * 16777619u;
    return sum;
}
static int blue_in_the_bar(void) { /* how much of the progress bar is filled */
    const UiMetrics *m = Display_GetMetrics();
    int y = m->edgeInset + ((DISPLAY_HEIGHT - 2 * m->edgeInset) / m->fontScale - 18) * m->fontScale + 3 * m->fontScale, count = 0;
    uint16_t empty = DisplayFb_GetPixels()[y * DISPLAY_WIDTH + DISPLAY_WIDTH - m->textMargin - 4 * m->fontScale];
    for (int x = m->textMargin + 3 * m->fontScale; x < DISPLAY_WIDTH - m->textMargin - 4 * m->fontScale; x++) count += DisplayFb_GetPixels()[y * DISPLAY_WIDTH + x] != empty;
    return count;
}

static void test_the_disc_docks_screen(void) {
    RipStatus rip = { .magic = RIP_STATUS_MAGIC, .version = RIP_STATUS_VERSION, .stage = RIP_STAGE_COPYING, .track = 2, .tracks = 9,
                      .album = "Night Drive", .artist = "The Paper Lanterns", .title = "Paper Boats", .message = "The card is full" };
    int before = -1;
    for (unsigned i = 0; i < 10; i++) {
        rip.permille = (uint16_t)(i * 100);
        MenuRenderer_RenderRip(&s_ui, &rip, 0);
        TEST_ASSERT_GREATER_THAN(before, blue_in_the_bar());
        before = blue_in_the_bar();
    }
    uint32_t sum[8] = {0};
    for (unsigned stage = 0; stage <= RIP_STAGE_FAILED; stage++) {
        rip.stage = (uint8_t)stage;
        MenuRenderer_RenderRip(&s_ui, &rip, 0);
        sum[stage] = frame_sum();
        for (unsigned other = 2; other < stage; other++) TEST_ASSERT_NOT_EQUAL(sum[other], sum[stage]);
    }
    /* A disc that was already on the card finishes without copying a track. */
    rip.track = 0;
    rip.stage = RIP_STAGE_FINISHING;
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    TEST_ASSERT_NOT_EQUAL(sum[RIP_STAGE_IDENTIFYING], frame_sum());
    rip.track = 2;
    /* Songs that could not be read: how many, and which. More than there are is nonsense. */
    uint32_t some[4];
    rip.stage = RIP_STAGE_DONE;
    strcpy(rip.message, "Song 3 can't be read.");
    rip.unread = 1;
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    some[0] = frame_sum();
    rip.unread = 2;
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    some[1] = frame_sum();
    strcpy(rip.message, "Songs 3 and 5 can't be read.");
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    some[2] = frame_sum();
    rip.unread = 0;
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    some[3] = frame_sum();
    TEST_ASSERT_EQUAL(sum[RIP_STAGE_DONE], some[3]); /* the message is not for a good copy */
    for (unsigned i = 0; i < 4; i++) {
        for (unsigned other = 0; other < i; other++) TEST_ASSERT_NOT_EQUAL(some[other], some[i]);
    }
    strcpy(rip.message, "The card is full");
    /* A long title moves, and a finished screen does not. */
    memset(rip.title, 'W', sizeof(rip.title) - 1u);
    rip.stage = RIP_STAGE_COPYING;
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    TEST_ASSERT_TRUE(MenuRenderer_IsAnimating());
    rip.stage = RIP_STAGE_DONE;
    MenuRenderer_RenderRip(&s_ui, &rip, 0);
    TEST_ASSERT_FALSE(MenuRenderer_IsAnimating());
    /* Whatever a dock may send, nothing is drawn outside the screen. */
    memset(rip.album, 'a', sizeof(rip.album) - 1u), memset(rip.artist, ' ', sizeof(rip.artist) - 1u), memset(rip.message, 'm', sizeof(rip.message) - 1u);
    rip.track = rip.tracks = 255, rip.seconds_left = 65535, rip.permille = 1000, rip.doubtful = UINT32_MAX;
    for (unsigned stage = 0; stage <= RIP_STAGE_FAILED; stage++) {
        rip.stage = (uint8_t)stage;
        rip.unread = stage % 2u ? 255 : 0;
        MenuRenderer_RenderRip(&s_ui, &rip, 123456);
        rip.unread = stage % 2u ? 0 : 255;
        MenuRenderer_RenderRip(&s_ui, &rip, 123456);
    }
    MenuRenderer_Render(&s_ui, s_now);
}

static void test_input_that_only_clears_a_message(void) {
    TEST_ASSERT_FALSE(discardInput());
    handleButtonRelease(BUTTON_MENU, 0);
    TEST_ASSERT_FALSE(discardInput());
    handleButtonPress(BUTTON_MENU, 0);
    TEST_ASSERT_TRUE(discardInput());
    handleButtonRelease(BUTTON_MENU, 0); /* of the button that was forgotten */
    uint32_t slides = s_ui.slides;
    (void)processUIEvents(&s_ui, 20);
    TEST_ASSERT_EQUAL(slides, s_ui.slides);
    handleRotation(1, 0);
    TEST_ASSERT_TRUE(discardInput());
    TEST_ASSERT_FALSE(discardInput());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_menus_stay_clear_of_the_corners);
    RUN_TEST(test_menus_slide);
    RUN_TEST(test_messages);
    RUN_TEST(test_drawing_is_clipped);
    RUN_TEST(test_colors);
    RUN_TEST(test_browsing_and_playing);
    RUN_TEST(test_play_starts_the_chosen_row);
    RUN_TEST(test_main_menu_of_each_player);
    RUN_TEST(test_shuffle_songs);
    RUN_TEST(test_press_queued_after_clock_sample_is_a_tap);
    RUN_TEST(test_hold_across_clock_wrap);
    RUN_TEST(test_on_the_go);
    RUN_TEST(test_scrolling_speeds_up);
    RUN_TEST(test_scrubbing);
    RUN_TEST(test_volume_and_its_limit);
    RUN_TEST(test_settings);
    RUN_TEST(test_restore_after_clearing_on_the_go);
    RUN_TEST(test_restore_uses_the_current_on_the_go_length);
    RUN_TEST(test_going_on_where_it_stopped);
    RUN_TEST(test_covers_are_loaded_in_order_of_need);
    RUN_TEST(test_covers_no_longer_wanted_are_given_up);
    RUN_TEST(test_cover_flow);
    RUN_TEST(test_the_disc_docks_screen);
    RUN_TEST(test_input_that_only_clears_a_message);
    return UNITY_END();
}
