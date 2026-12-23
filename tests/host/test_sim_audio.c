/* Exercise the simulator's real producer and SDL callback with dummy output.
 * Run this target with ThreadSanitizer to check both sides of the audio lock. */
#include "make_audio.h"
#include "nuno/audio_buffer.h"
#include "nuno/audio_pipeline.h"
#include "nuno/filesystem.h"
#include "nuno/music_library.h"
#include "nuno/platform.h"
#include "nuno/settings.h"
#include "platform/sim/audio_controller.h"
#include "platform/sim/storage_file.h"
#include "ui_tasks.h"

#include <sys/stat.h>
#include <unistd.h>

#define MUSIC "nuno_test_sim_audio"
static UIState ui;

void setUp(void) {
    (void)mkdir(MUSIC, 0755);
    write_flac_file(MUSIC "/a.flac", 44100, 16, 2, 6144, NULL, 0);
    write_flac_file(MUSIC "/b.flac", 44100, 16, 2, 6144, NULL, 0);
    StorageFile_SetFolder(MUSIC);
    Settings_Reset();
    initUIState(&ui);
    TEST_ASSERT_TRUE(SimAudio_Init());
    UIState_SetPlaybackHandler(&ui, SimAudio_PlayTrack, NULL);
}

void tearDown(void) {
    SimAudio_Shutdown();
    FileSystem_CloseFile();
    MusicLibrary_Clear();
    discardInput();
    remove(MUSIC "/a.flac");
    remove(MUSIC "/b.flac");
    remove(MUSIC "/nuno-0.bin");
    rmdir(MUSIC);
}

static void test_custom_folder_keeps_saved_playback_modes(void) {
    Settings_Set(SETTING_SHUFFLE, SHUFFLE_SONGS);
    Settings_Set(SETTING_REPEAT, REPEAT_ONE);
    Settings_Save();
    Settings_Load();
    SimAudio_LoadLibrary(&ui, MUSIC);
    TEST_ASSERT_EQUAL_UINT(2, MusicLibrary_GetTrackCount());
    TEST_ASSERT_EQUAL(SHUFFLE_SONGS, MusicLibrary_GetShuffle());
    TEST_ASSERT_EQUAL(REPEAT_ONE, MusicLibrary_GetRepeat());
}

static void test_saved_mute_silences_the_cued_audio(void) {
    Settings_Set(SETTING_VOLUME, 0);
    Settings_Save();
    Settings_Load();
    SimAudio_LoadLibrary(&ui, MUSIC);
    TEST_ASSERT_EQUAL_UINT(0, AudioPipeline_GetVolume());
    MusicList songs = MusicCatalog_List(MUSIC_LIST_TRACKS);
    TEST_ASSERT_TRUE(AudioPipeline_CueList(&songs, 0, 0));
    const int32_t *block = AudioBuffer_GetBuffer();
    for (size_t i = 0; i < AUDIO_BUFFER_SIZE; ++i) {
        TEST_ASSERT_EQUAL_INT32(0, block[i]);
    }
}

static void test_sound_check_during_gapless_transitions(void) {
    SimAudio_LoadLibrary(&ui, MUSIC);
    MusicLibrary_SetRepeat(REPEAT_ALL);
    openList(&ui, "Songs", MusicCatalog_List(MUSIC_LIST_TRACKS));
    handleButtonPress(BUTTON_PLAY, 0);
    SimAudio_UpdateUI(&ui, 0);
    TEST_ASSERT_TRUE(ui.track.playing);
    openMenu(&ui, MENU_SETTINGS);
    Menu *menu = currentMenu(&ui);
    while (menu->selectedIndex < menu->itemCount) {
        MenuRow row = getMenuRow(menu, menu->selectedIndex);
        if (row.action == ROW_SETTING && row.target == SETTING_SOUND_CHECK) {
            break;
        }
        menu->selectedIndex++;
    }
    TEST_ASSERT_LESS_THAN(menu->itemCount, menu->selectedIndex);

    uint32_t start = platform_get_time_ms();
    while (AudioPipeline_GetTrackChangeCount() < 4u) {
        uint32_t now = platform_get_time_ms();
        TEST_ASSERT_LESS_THAN_UINT32(5000u, now - start);
        int before = Settings_Get(SETTING_SOUND_CHECK);
        handleButtonPress(BUTTON_CENTER, now);
        handleButtonRelease(BUTTON_CENTER, now);
        SimAudio_UpdateUI(&ui, now);
        TEST_ASSERT_EQUAL(!before, Settings_Get(SETTING_SOUND_CHECK));
        TEST_ASSERT_TRUE(ui.track.playing);
        TEST_ASSERT_EQUAL_UINT(ui.track.song + 1u, ui.track.position);
        platform_delay_ms(2);
    }
}

int main(void) {
    setenv("SDL_AUDIODRIVER", "dummy", 1);
    UNITY_BEGIN();
    RUN_TEST(test_custom_folder_keeps_saved_playback_modes);
    RUN_TEST(test_saved_mute_silences_the_cued_audio);
    RUN_TEST(test_sound_check_during_gapless_transitions);
    return UNITY_END();
}
