#include "nuno/audio_buffer.h"
#include "nuno/audio_pipeline.h"
#include "nuno/display.h"
#include "nuno/display_fb.h"
#include "nuno/music_library.h"
#include "menu_renderer.h"
#include "ui_state.h"
#include "ui_tasks.h"
#include "unity.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* The UI only needs these from the audio side. */
static const MusicLibraryTrack *s_track;
static uint32_t s_track_seconds;
PipelineState AudioPipeline_GetState(void) { return PIPELINE_STATE_STOPPED; }
bool AudioPipeline_Play(void) { return false; }
bool AudioPipeline_Pause(void) { return false; }
bool AudioPipeline_Skip(void) { return false; }
bool AudioPipeline_Previous(void) { return false; }
bool AudioPipeline_SetVolume(uint8_t volume) { (void)volume; return true; }
bool AudioPipeline_ConsumeTrackChanged(void) { return false; }
void AudioPipeline_HandleEndOfFile(void) {}
BufferState AudioBuffer_GetState(void) { return BUFFER_STATE_EMPTY; }
uint32_t AudioBuffer_GetTrackSeconds(void) { return s_track_seconds; }
const MusicLibraryTrack *MusicLibrary_GetCurrentTrack(void) { return s_track; }

static UIState s_ui;
static int s_flushes;

static bool count_flush(const uint16_t *pixels) {
    s_flushes += (pixels == DisplayFb_GetPixels());
    return true;
}

void setUp(void) {
    TEST_ASSERT_TRUE(Display_Init(NULL, NunoMini_GetProfile()));
    TEST_ASSERT_TRUE(MenuRenderer_Init());
    initUIState(&s_ui);
    DisplayFb_SetFlush(count_flush);
    s_flushes = 0;
}
void tearDown(void) {
    DisplayFb_SetFlush(NULL);
    MusicCatalog_Clear();
    s_track = NULL;
}

static uint16_t pixel(int x, int y) { return DisplayFb_GetPixels()[y * 280 + x]; }

static void save(const char *name) {
    FILE *file = fopen(name, "wb");
    TEST_ASSERT_NOT_NULL(file);
    fprintf(file, "P6 280 240 255\n");
    for (int i = 0; i < 280 * 240; ++i) {
        uint16_t p = DisplayFb_GetPixels()[i];
        uint8_t rgb[3] = { (uint8_t)((p >> 11) << 3), (uint8_t)(((p >> 5) & 63) << 2), (uint8_t)((p & 31) << 3) };
        fwrite(rgb, 1, 3, file);
    }
    fclose(file);
}

/* Text and icons are drawn in near-black, white or not at all; backgrounds are
 * light or blue. Anything dark in a cut-off corner is lost content. */
static void assert_corners_clear(void) {
    /* The shell can hide this many rows; only backgrounds may be there. */
    const int hidden = NunoMini_GetProfile()->metrics.edgeInset;
    for (int y = 0; y < 240; ++y) {
        if (y >= hidden && y < 240 - hidden) continue;
        for (int x = 0; x < 280; ++x) {
            TEST_ASSERT_TRUE_MESSAGE(((pixel(x, y) >> 5) & 63) > 20, "content behind the shell");
        }
    }

    const int radius = NunoMini_GetProfile()->screen.cornerRadius;
    for (int y = 0; y < 240; ++y) {
        int from_edge = y < 120 ? y : 239 - y;
        if (from_edge >= radius) continue;
        float dy = (float)(radius - from_edge) - 0.5f;
        int inset = radius - (int)sqrtf((float)(radius * radius) - dy * dy);
        for (int x = 0; x < inset; ++x) {
            uint16_t left = pixel(x, y), right = pixel(279 - x, y);
            TEST_ASSERT_TRUE_MESSAGE(((left >> 5) & 63) > 20, "content under the left corner");
            TEST_ASSERT_TRUE_MESSAGE(((right >> 5) & 63) > 20, "content under the right corner");
            if (y >= NunoMini_GetProfile()->metrics.titleBarHeight) { /* the title bar itself starts out white */
                TEST_ASSERT_TRUE_MESSAGE(left != 0xFFFF && right != 0xFFFF, "selected text under a corner");
            }
        }
    }
}

static void test_main_menu(void) {
    MenuRenderer_Render(&s_ui, 0);
    TEST_ASSERT_EQUAL(1, s_flushes);
    save("screen_menu.ppm");
    assert_corners_clear();
}

static void test_long_list_scrolls_with_the_selection_fully_visible(void) {
    s_ui.currentMenu.itemCount = MAX_MENU_ITEMS;
    for (int i = 0; i < MAX_MENU_ITEMS; ++i) {
        snprintf(s_ui.currentMenu.items[i].text, MAX_ITEM_LENGTH, "Item %d with a very long name", i);
        s_ui.currentMenu.items[i].submenu = MENU_MUSIC;
    }
    for (int i = 1; i < MAX_MENU_ITEMS; ++i) {
        scrollDown(&s_ui);
        MenuRenderer_FinishAnimations();
        MenuRenderer_Render(&s_ui, 0);
        int slot = s_ui.currentMenu.selectedIndex - s_ui.currentMenu.scrollOffset;
        TEST_ASSERT_TRUE(slot >= 0 && slot < 7);
        assert_corners_clear();
    }
    TEST_ASSERT_EQUAL(3, s_ui.currentMenu.scrollOffset);
    save("screen_list.ppm");
}

static void press(uint8_t button) {
    static uint32_t now;
    now += 1000;
    handleButtonPress(&s_ui, button, now);
    processUIEvents(&s_ui, now);
    MenuRenderer_FinishAnimations();
    MenuRenderer_Render(&s_ui, now);
}

static void test_now_playing(void) {
    static const MusicLibraryTrack track = {
        .title = "A title that is a good deal too long to fit", .artist = "Kimiko Ishizaka",
        .album = "Open Goldberg Variations", .folder = "", .filename = "", .duration_seconds = 4000,
    };
    navigateToMenu(&s_ui, MENU_NOW_PLAYING);
    MenuRenderer_Render(&s_ui, 0);
    assert_corners_clear(); /* nothing playing */

    s_track = &track;
    s_track_seconds = 399;
    TEST_ASSERT_TRUE(updateNowPlaying(&s_ui));
    TEST_ASSERT_FALSE(updateNowPlaying(&s_ui)); /* nothing new: no redraw */
    s_track_seconds = 400;
    TEST_ASSERT_TRUE(updateNowPlaying(&s_ui));
    TEST_ASSERT_EQUAL(400, s_ui.currentTrackTime);
    TEST_ASSERT_EQUAL(4000, s_ui.totalTrackTime);
    TEST_ASSERT_EQUAL_STRING(track.title, s_ui.currentTrackTitle);
    MenuRenderer_Render(&s_ui, 0);
    save("screen_playing.ppm");
    assert_corners_clear();
}

static MusicList s_played;
static size_t s_played_row;
static bool play(void *context, const MusicList *list, size_t row) {
    (void)context;
    s_played = *list;
    s_played_row = row;
    return true;
}

static void test_browsing_music(void) {
    press(BUTTON_CENTER); /* Music, with nothing on the card */
    TEST_ASSERT_EQUAL(MENU_MUSIC, s_ui.currentMenuType);
    scrollBy(&s_ui, 3);
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL_STRING("Songs", s_ui.currentMenu.title);
    TEST_ASSERT_EQUAL_STRING("No Music", getMenuRow(&s_ui, 0).text);
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL(MENU_LIST, s_ui.currentMenuType);
    press(BUTTON_MENU);

    TEST_ASSERT_TRUE(MusicCatalog_Scan(NUNO_SAMPLE_MUSIC, NULL, NULL));
    libraryChanged(&s_ui);
    UIState_SetPlaybackHandler(&s_ui, play, NULL);
    TEST_ASSERT_EQUAL(3, s_ui.currentMenu.selectedIndex);
    scrollBy(&s_ui, -1);
    press(BUTTON_CENTER); /* Albums */
    TEST_ASSERT_EQUAL_STRING("Albums", s_ui.currentMenu.title);
    assert_corners_clear();
    save("screen_albums.ppm");
    press(BUTTON_CENTER);
    TEST_ASSERT_TRUE(MusicList_IsPlayable(&s_ui.currentMenu.list));
    scrollBy(&s_ui, 1);
    assert_corners_clear();
    save("screen_songs.ppm");
    press(BUTTON_CENTER);
    TEST_ASSERT_EQUAL(MENU_NOW_PLAYING, s_ui.currentMenuType);
    TEST_ASSERT_EQUAL(1, s_played_row);
    TEST_ASSERT_EQUAL(MUSIC_LIST_TRACKS, s_played.kind);
    TEST_ASSERT_TRUE(s_ui.totalTrackTime > 60);

    /* The way back passes through the same places, with the same rows. */
    press(BUTTON_MENU);
    TEST_ASSERT_EQUAL(1, s_ui.currentMenu.selectedIndex);
    press(BUTTON_MENU);
    TEST_ASSERT_EQUAL_STRING("Albums", s_ui.currentMenu.title);
    press(BUTTON_CENTER);
    MusicCatalog_Clear(); /* the card was taken out */
    libraryChanged(&s_ui);
    TEST_ASSERT_EQUAL(MENU_MUSIC, s_ui.currentMenuType);
    TEST_ASSERT_EQUAL(2, s_ui.currentMenu.selectedIndex);
    TEST_ASSERT_EQUAL(0, s_ui.totalTrackTime);
    press(BUTTON_MENU);
    TEST_ASSERT_EQUAL(MENU_MAIN, s_ui.currentMenuType);
}

/* Turning the wheel steadily crosses a long list in a few turns; single steps
 * and short lists still move one row at a time. */
static void test_scrolling_speeds_up(void) {
    navigateToMenu(&s_ui, MENU_MUSIC);
    s_ui.currentMenuType = MENU_LIST;
    s_ui.currentMenu.itemCount = 5000;
    uint32_t now = 100000;
    int steps = 0;
    for (; s_ui.currentMenu.selectedIndex < 4999 && steps < 1000; ++steps) {
        handleRotation(&s_ui, 1, now += 20);
        processUIEvents(&s_ui, now);
        if (steps < 10) TEST_ASSERT_EQUAL(steps + 1, s_ui.currentMenu.selectedIndex);
    }
    TEST_ASSERT_TRUE(steps < 200);
    handleRotation(&s_ui, -1, now += 20);
    processUIEvents(&s_ui, now);
    TEST_ASSERT_EQUAL(4998, s_ui.currentMenu.selectedIndex);

    s_ui.currentMenu.itemCount = 40;
    s_ui.currentMenu.selectedIndex = 0;
    for (int i = 1; i < 40; ++i) {
        handleRotation(&s_ui, 1, now += 20);
        processUIEvents(&s_ui, now);
        TEST_ASSERT_EQUAL(i, s_ui.currentMenu.selectedIndex);
    }
}

static void test_messages(void) {
    static const char *const shared[] = { "CONNECTED", "", "EJECT BEFORE", "UNPLUGGING" };
    static const char *const reading[] = { "READING MUSIC", "10000 OF 10000" };
    MenuRenderer_RenderMessage(shared, 4u);
    save("screen_connected.ppm");
    assert_corners_clear();
    MenuRenderer_RenderMessage(reading, 2u);
    save("screen_reading.ppm");
    assert_corners_clear();
    TEST_ASSERT_LESS_THAN(280 - 2 * 20, Display_MeasureText(reading[1]));

    /* A single line is centred, give or take the space below the letters. */
    static const char *const one[] = { "BATTERY EMPTY" };
    MenuRenderer_RenderMessage(one, 1u);
    int first = 240, last = -1;
    for (int y = 0; y < 240; ++y) {
        for (int x = 0; x < 280; ++x) {
            if (((pixel(x, y) >> 5) & 63) < 20) {
                if (y < first) first = y;
                last = y;
            }
        }
    }
    TEST_ASSERT_INT_WITHIN(3, 120, (first + last + 1) / 2);
}

static void test_drawing_is_clipped(void) {
    Display_FillRect(-50, -50, 1000, 1000, COLOR_ROLE_FOREGROUND);
    Display_DrawText("clipped", 270, 235, COLOR_ROLE_BACKGROUND);
    Display_DrawText("clipped", -10, -5, COLOR_ROLE_BACKGROUND);
    TEST_ASSERT_EQUAL_HEX16(pixel(100, 100), pixel(279, 0));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_main_menu);
    RUN_TEST(test_long_list_scrolls_with_the_selection_fully_visible);
    RUN_TEST(test_now_playing);
    RUN_TEST(test_browsing_music);
    RUN_TEST(test_scrolling_speeds_up);
    RUN_TEST(test_messages);
    RUN_TEST(test_drawing_is_clipped);
    return UNITY_END();
}
