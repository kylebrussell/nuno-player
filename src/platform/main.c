#include "nuno/apple_wheel.h"
#include "nuno/audio_buffer.h"
#include "nuno/audio_pipeline.h"
#include "nuno/audio_task.h"
#include "nuno/board_config.h"
#include "nuno/controls.h"
#include "nuno/cs43131.h"
#include "nuno/display.h"
#include "nuno/dma.h"
#include "nuno/filesystem.h"
#include "nuno/input.h"
#include "nuno/input_mapper.h"
#include "nuno/music_library.h"
#include "nuno/platform.h"
#include "nuno/power.h"
#include "nuno/screen.h"
#include "nuno/sd_card.h"
#include "nuno/settings.h"
#include "nuno/sleep.h"
#include "nuno/standby.h"
#include "nuno/usb_drive.h"
#include "nuno/usb_share.h"

#include "artwork.h"
#include "menu_renderer.h"
#include "playing_memory.h"
#include "ui_state.h"
#include "ui_tasks.h"

#include "FreeRTOS.h"
#include "task.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

/*
 * nuno-mini firmware. Six tasks, the most urgent first:
 *
 *   AudioProd  decodes ahead of the DMA (audio_task.c)
 *   Charger    sets the input current on each USB power change
 *   Input      reads the Click Wheel every 10 ms while it is in use
 *   USB        serves the card to a computer (usb_drive.c)
 *   App        everything else: start-up, menus, screen, card, battery
 *   Artwork    loads album covers for the screen
 *
 * On battery with the screen dark and nothing playing they all wait, and
 * the processor switches its clocks off until an input changes (sleep.c).
 */

#define APP_STACK_WORDS     (NUNO_DECODER_STACK_BYTES / sizeof(StackType_t)) /* opens files too */
#define APP_PRIORITY        (tskIDLE_PRIORITY + 2)
#define INPUT_STACK_WORDS   (3u * 1024u / sizeof(StackType_t))
#define INPUT_PRIORITY      (tskIDLE_PRIORITY + 3)
#define CHARGER_STACK_WORDS (2u * 1024u / sizeof(StackType_t))
#define CHARGER_PRIORITY    (tskIDLE_PRIORITY + 3)
#define ARTWORK_STACK_WORDS (8u * 1024u / sizeof(StackType_t)) /* file names and picture headers */
#define ARTWORK_PRIORITY    (tskIDLE_PRIORITY + 1)

#define INPUT_PERIOD_MS       10u
#define LET_GO_MS             10000u /* longest wait for Play to be released */

#define AUTO_OFF_MS           (10u * 60u * 1000u) /* idle, not playing, on battery */
#define HOUSEKEEPING_MS       1000u
#define RESTING_CHECK_MS      30000u /* the same, while the processor is stopped */
#define CARD_RETRY_MS         5000u
#define MESSAGE_MS            2000u
#define RIP_RESULT_MS      600000u /* what became of a CD stays on the screen for */
#define RIP_SILENT_MS      150000u /* the dock tells twice a second, but a scratch can take it a while */
#define SAVE_SETTINGS_MS      3000u /* after the last input, to spare the flash */

/* How long to stay awake after an input changed, and how long the 5 V input must
 * be steady before it counts. */
#define SETTLE_MS             1000u
#define CABLE_STEADY_MS       200u

static TaskHandle_t s_app_task = NULL;
static TaskHandle_t s_input_task = NULL;
static TaskHandle_t s_charger_task = NULL;
static TaskHandle_t s_artwork_task = NULL;
static atomic_uint s_edge_ms;      /* last change of any input */
static atomic_uint s_plug_edge_ms; /* last change of the card slot or 5 V input */
static atomic_uint s_last_activity_ms;
static atomic_bool s_power_off_requested;
static atomic_bool s_screen_on;
static atomic_bool s_buttons_down;

/* The input task or an interrupt can set these after the caller has read the
 * clock. That is just now, not 49 days ago. */
static uint32_t ms_since(uint32_t now, atomic_uint *then) {
    uint32_t elapsed = now - atomic_load(then);
    return elapsed > INT32_MAX ? 0u : elapsed;
}

/* Runs in an interrupt, which is also what ends Stop 2. */
static void input_edge(uint8_t input) {
    BaseType_t woken = pdFALSE;
    uint32_t now = HAL_GetTick();
    atomic_store(&s_edge_ms, now);
    vTaskNotifyGiveFromISR(s_input_task, &woken);
    if (input == PLATFORM_PIN_USB_POWER_N) {
        vTaskNotifyGiveFromISR(s_charger_task, &woken);
    }
    if (input == PLATFORM_PIN_SD_DETECT_N || input == PLATFORM_PIN_USB_POWER_N) {
        atomic_store(&s_plug_edge_ms, now);
        vTaskNotifyGiveFromISR(s_app_task, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

/* Keep charging independent of prolonged card scans in the App task. The
 * first notification follows Board_WatchInputs, then each power-good edge
 * interrupts the timed wait, including edges during a previous update. */
static void charger_task(void *parameters) {
    (void)parameters;
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        bool changed = ulTaskNotifyTake(pdTRUE, wait) != 0u;
        uint32_t wait_ms = Power_ServiceCharger(changed);
        wait = wait_ms ? pdMS_TO_TICKS(wait_ms) : portMAX_DELAY;
    }
}

/* --- Input task ------------------------------------------------------- */

static bool hold_is_on(void) {
    return !platform_gpio_read(PLATFORM_PIN_HOLD_N);
}

/* One step of the controls. Returns true if the user did something. */
static bool update_controls(Controls *controls, bool hold, uint32_t now) {
    ControlsOutput output =
        Controls_PollWheel(controls, hold, atomic_load(&s_screen_on), now);
    if (output.activity) {
        atomic_store(&s_last_activity_ms, now);
    }
    if (output.power_off) {
        atomic_store(&s_power_off_requested, true);
    }
    return output.activity || output.power_off;
}

static void input_task(void *parameters) {
    (void)parameters;

    /* If a button switched the player on, the wheel is already running. */
    Controls controls;
    Controls_Init(&controls, AppleWheel_GetState().buttons);

    TickType_t wake = xTaskGetTickCount();
    bool resting = false;
    for (;;) {
        if (resting) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY); /* until an input changes */
            wake = xTaskGetTickCount();
        } else {
            vTaskDelayUntil(&wake, pdMS_TO_TICKS(INPUT_PERIOD_MS));
        }

        /* The hold switch cuts the wheel's power, as on an iPod. */
        uint32_t now = platform_get_time_ms();
        bool active = update_controls(&controls, hold_is_on(), now);
        atomic_store(&s_buttons_down, AppleWheel_GetState().buttons != 0u);

        if (active || Input_GetPendingCount() > 0u) {
            xTaskNotifyGive(s_app_task);
        }
        resting = AppleWheel_IsQuiet() && !active && !atomic_load(&s_screen_on) &&
                  ms_since(now, &s_edge_ms) >= SETTLE_MS;
    }
}

/* --- Artwork task ----------------------------------------------------- */

static void wake_artwork(void) {
    xTaskNotifyGive(s_artwork_task);
}

static void artwork_task(void *parameters) {
    (void)parameters;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (Artwork_Work()) {
            xTaskNotifyGive(s_app_task);
        }
    }
}

/* --- App task --------------------------------------------------------- */

static UIState s_ui;
static bool s_audio_ready = false;
static bool s_headphones = false;
static const char *s_message = NULL; /* shown over the menu for a moment */
static uint32_t s_message_ms = 0u;
static bool s_dirty = true;
static bool s_cable = false;         /* 5 V present, debounced */
static UsbShare s_share;
static bool s_shared = false;        /* a computer has the card */
static bool s_shared_card = false;   /* and there is one in the slot */
static RipStatus s_rip;              /* the last word from the disc dock */
static bool s_rip_shown = false;     /* also for a while after it has finished */
static uint32_t s_rip_ms = 0u;

static void show_message(const char *message) {
    s_message = message;
    s_message_ms = platform_get_time_ms();
    s_dirty = true;
}

static void draw(uint32_t now) {
    if (s_message) {
        MenuRenderer_RenderMessage(&s_message, 1u);
    } else if (s_rip_shown) {
        MenuRenderer_RenderRip(&s_ui, &s_rip, now);
    } else if (s_shared) {
        static const char *const with_card[] = { "Connected", "", "Eject before", "unplugging" };
        static const char *const without[] = { "Connected", "", "Insert a card" };
        if (s_shared_card) {
            MenuRenderer_RenderMessage(with_card, 4u);
        } else {
            MenuRenderer_RenderMessage(without, 3u);
        }
    } else {
        MenuRenderer_Render(&s_ui, now);
    }
    s_dirty = false;
}

/* Called by the menus with the audio lock held. */
static bool play_track(void *context, const MusicList *list, size_t row) {
    (void)context;
    if (!s_audio_ready) {
        show_message("Audio fault");
        return false;
    }
    if (!SdCard_IsMounted()) {
        show_message("Insert a card");
        return false;
    }
    if (!AudioPipeline_PlayList(list, row)) {
        show_message("Cannot play this");
        return false;
    }
    return true;
}

static void stop_and_unmount(void) {
    Artwork_Stop();
    AudioTask_Lock();
    PlayingMemory_Save();
    (void)AudioPipeline_Stop();
    FileSystem_CloseFile();
    SdCard_Unmount();
    MusicLibrary_Clear();
    libraryChanged(&s_ui);
    AudioTask_Unlock();
    s_dirty = true;
}

static void switch_off(bool battery_empty) {
    const char *message = battery_empty ? "Battery empty" : NULL;
    if (message && atomic_load(&s_screen_on)) {
        show_message(message);
        draw(platform_get_time_ms());
    }
    stop_and_unmount();
    Settings_Save();
    if (message) {
        platform_delay_ms(MESSAGE_MS);
    }
    UsbDrive_SetCable(false);

    /* Play is still down, and pressing a button is what switches the player on. */
    Screen_SetPower(false);
    for (uint32_t ms = 0u; ms < LET_GO_MS && atomic_load(&s_buttons_down); ms += INPUT_PERIOD_MS) {
        platform_delay_ms(INPUT_PERIOD_MS);
    }
    Power_Off(battery_empty);
}

static bool start_audio(void) {
    if (!AudioPipeline_Init() || !DMA_Init()) {
        return false;
    }
    UIState_SetPlaybackHandler(&s_ui, play_track, NULL);
    return AudioPipeline_SetVolume((uint8_t)Settings_Get(SETTING_VOLUME));
}

static void update_playback(void) {
    /* Pulling the plug out pauses, so the player does not play to nobody. */
    bool present = false;
    if (AudioPipeline_GetState() == PIPELINE_STATE_PLAYING &&
        CS43131_HeadphonesPresent(&present)) {
        if (s_headphones && !present) {
            (void)AudioPipeline_Pause();
        }
        s_headphones = present;
    }
    if (updateNowPlaying(&s_ui)) {
        s_dirty = true;
    }
}

static void update_screen_power(uint32_t now) {
    static int brightness = 0;
    bool wanted = ms_since(now, &s_last_activity_ms) < Settings_BacklightMs();
    if (wanted != atomic_load(&s_screen_on)) {
        Screen_SetPower(wanted);
        if (wanted) {
            MenuRenderer_Init(); /* nothing to slide away from */
            draw(now);
            Screen_Finish();
            brightness = 0;
        }
        atomic_store(&s_screen_on, wanted);
    }
    if (wanted && brightness != Settings_Get(SETTING_BRIGHTNESS)) {
        brightness = Settings_Get(SETTING_BRIGHTNESS);
        Screen_SetBacklight((uint8_t)brightness);
    }
}

static void light_screen(uint32_t now) {
    atomic_store(&s_last_activity_ms, now);
    s_dirty = true;
}

/* --- Card: ours or a computer's --------------------------------------- */

/* Also keeps the USB port switched on exactly while there is a cable. */
static bool computer_wants_card(uint32_t now) {
    bool cable = !platform_gpio_read(PLATFORM_PIN_USB_POWER_N);
    if (cable != s_cable && ms_since(now, &s_plug_edge_ms) >= CABLE_STEADY_MS) {
        s_cable = cable;
    }
    UsbDrive_SetCable(s_cable);
    UsbShareInput input = {
        .cable = s_cable,
        .configured = UsbDrive_IsConfigured(),
        .ejected = UsbDrive_IsEjected(),
    };
    return UsbShare_Update(&s_share, &input, now);
}

/* Reading the music can take a while the first time a card is seen. */
static bool show_progress(void *context, size_t done, size_t total) {
    static uint32_t last_ms = 0u;
    (void)context;
    uint32_t now = platform_get_time_ms();
    if (now - last_ms < 100u) {
        return true;
    }
    last_ms = now;
    Board_FeedWatchdog();

    char count[24];
    if (total > 0u) {
        snprintf(count, sizeof(count), "%u of %u", (unsigned)done, (unsigned)total);
    } else {
        snprintf(count, sizeof(count), "%u songs", (unsigned)done);
    }
    const char *const lines[] = { "Reading music", count };
    light_screen(now);
    update_screen_power(now);
    MenuRenderer_RenderMessage(lines, 2u);

    return !atomic_load(&s_power_off_requested) && SdCard_Present() && !computer_wants_card(now);
}

static void drop_input(void) {
    InputEvent event;
    while (Input_PopEvent(&event)) {
    }
    (void)discardInput();
}

static void read_card(void) {
    if (!SdCard_Mount()) {
        return;
    }
    (void)MusicLibrary_Rescan(show_progress, NULL);
    libraryChanged(&s_ui);
    drop_input(); /* pressed at a screen that was not a menu */
    if (s_audio_ready) {
        AudioTask_Lock();
        PlayingMemory_Restore();
        (void)updateNowPlaying(&s_ui);
        AudioTask_Unlock();
    }
    if (MusicCatalog_IsFull()) {
        show_message("Library full");
    }
    s_dirty = true;
}

static bool s_card_tried = false;

static bool card_attempt_due(uint32_t now) {
    static uint32_t last_ms = 0u;
    if (s_card_tried && now - last_ms < CARD_RETRY_MS) {
        return false;
    }
    s_card_tried = true;
    last_ms = now;
    return true;
}

/* While the dock copies a disc the screen stays on. The result stays until somebody
 * has seen it. */
static void follow_rip(uint32_t now) {
    static uint32_t seen = 0u;
    if (UsbDrive_GetRip(&s_rip, &seen)) {
        s_rip_shown = s_rip.stage != RIP_STAGE_IDLE;
        s_rip_ms = now;
        light_screen(now);
        return;
    }
    if (!s_rip_shown || s_rip.stage >= RIP_STAGE_DONE) {
        if (s_rip_shown && now - s_rip_ms >= RIP_RESULT_MS) {
            s_rip_shown = false;
            s_dirty = true;
        }
        return;
    }
    if (!s_shared) {
        s_rip_shown = false;
        s_dirty = true;
        if (!UsbDrive_IsEjected()) { /* a clean eject can precede the result */
            show_message("CD not finished");
        }
    } else if (now - s_rip_ms >= RIP_SILENT_MS) {
        s_rip_shown = false;
        s_dirty = true;
    }
}

static void share_card(uint32_t now) {
    bool wanted = computer_wants_card(now);
    if (wanted != s_shared) {
        s_shared = wanted;
        UsbDrive_ShareCard(false);
        s_shared_card = false;
        s_card_tried = false; /* the new owner need not wait */
        stop_and_unmount();
        s_message = NULL;
        light_screen(now);
    }
    if (!s_shared) {
        return;
    }

    /* The menus are out of sight, and switching off would cut a copy short. */
    drop_input();
    atomic_store(&s_power_off_requested, false);

    if (s_shared_card && !SdCard_Present()) {
        UsbDrive_ShareCard(false);
        SdCard_Unmount();
        s_shared_card = false;
        light_screen(now);
    } else if (!s_shared_card && SdCard_Present() && card_attempt_due(now) && SdCard_OpenRaw()) {
        UsbDrive_ShareCard(true);
        s_shared_card = true;
        light_screen(now);
    }
}

/* About once a second: battery, card and automatic switch-off. */
static void housekeeping(uint32_t now) {
    PowerStatus power = Power_Poll();
    if (power.battery_empty) {
        switch_off(true);
    }
    if (power.battery_known && power.battery_percent != s_ui.batteryLevel) {
        s_ui.batteryLevel = power.battery_percent;
        s_dirty = true;
    }
    if (power.usb != s_ui.charging) {
        s_ui.charging = power.usb;
        s_dirty = true;
    }
    if (ms_since(now, &s_last_activity_ms) >= SAVE_SETTINGS_MS) {
        Settings_Save();
    }
    if (s_shared) {
        return;
    }

    if (SdCard_IsMounted() && !SdCard_Present()) {
        stop_and_unmount();
    } else if (!SdCard_IsMounted() && SdCard_Present() && card_attempt_due(now)) {
        read_card();
    }

    /* Reading a card may have taken minutes, so look at the clock again. */
    bool idle = ms_since(platform_get_time_ms(), &s_last_activity_ms) >= AUTO_OFF_MS;
    if (idle && !power.usb && AudioPipeline_GetState() != PIPELINE_STATE_PLAYING) {
        switch_off(false);
    }
}

/* --- App loop --------------------------------------------------------- */

static void start_up(void) {
    /* The charger and gauge must work even with the audio and display off. */
    (void)Board_InitPowerBus();
    (void)Power_Init();
    if (!Sleep_Init()) {
        Board_Fault();
    }
    Standby_Wait();
    atomic_store(&s_edge_ms, platform_get_time_ms());
    atomic_store(&s_plug_edge_ms, platform_get_time_ms());

    /* The 1.8 V rail feeds the DAC and the MCU pins that talk to it. */
    platform_gpio_write(PLATFORM_PIN_EN_1V8, true);
    platform_delay_ms(5u);
    HAL_PWREx_EnableVddIO2();
    (void)platform_i2c_init();

    if (xTaskCreate(charger_task, "Charger", CHARGER_STACK_WORDS, NULL,
                    CHARGER_PRIORITY, &s_charger_task) != pdPASS ||
        xTaskCreate(artwork_task, "Artwork", ARTWORK_STACK_WORDS, NULL,
                    ARTWORK_PRIORITY, &s_artwork_task) != pdPASS ||
        xTaskCreate(input_task, "Input", INPUT_STACK_WORDS, NULL, INPUT_PRIORITY, &s_input_task) != pdPASS) {
        Board_Fault();
    }
    Board_WatchInputs(input_edge);
    xTaskNotifyGive(s_charger_task); /* cover any change before interrupts were enabled */

    if (!Display_Init(NunoMini_GetProfile()) || !Screen_Init()) {
        Board_Fault();
    }
    initUIState(&s_ui);
    MenuRenderer_Init();
    Artwork_SetWake(wake_artwork);
    Settings_Load();
    atomic_store(&s_last_activity_ms, platform_get_time_ms());

    s_audio_ready = start_audio();
    if (!s_audio_ready) {
        show_message("Audio fault");
    }
    applySettings();

    if (!UsbDrive_Init()) {
        Board_Fault();
    }
}

/* Nothing is running that needs the clocks. */
static bool can_rest(uint32_t now) {
    return !atomic_load(&s_screen_on) && !s_cable &&
           AudioPipeline_GetState() != PIPELINE_STATE_PLAYING && !Artwork_IsBusy() &&
           ms_since(now, &s_plug_edge_ms) >= SETTLE_MS;
}

static void app_task(void *parameters) {
    (void)parameters;
    start_up();

    uint32_t last_housekeeping_ms = 0u;
    uint32_t housekeeping_period_ms = 0u; /* once straight away */
    for (;;) {
        Board_FeedWatchdog();
        uint32_t now = platform_get_time_ms();
        share_card(now);
        follow_rip(now);
        if (atomic_load(&s_power_off_requested)) {
            switch_off(false);
        }
        if (now - last_housekeeping_ms >= housekeeping_period_ms) {
            last_housekeeping_ms = now;
            housekeeping(now);
            now = platform_get_time_ms();
        }
        if (s_message && now - s_message_ms >= MESSAGE_MS) {
            s_message = NULL;
            s_dirty = true;
        }

        bool locked = hold_is_on();
        if (locked != s_ui.locked) {
            s_ui.locked = locked;
            s_dirty = true;
        }
        if (Artwork_TakeNews()) {
            s_dirty = true;
        }

        AudioTask_Lock();
        InputMapper_ProcessEvents();
        if (s_rip_shown && !s_shared && discardInput()) { /* a touch clears the result, and only that */
            s_rip_shown = false;
            s_dirty = true;
        }
        now = platform_get_time_ms(); /* include presses queued while waiting for the lock */
        if (processUIEvents(&s_ui, now)) {
            s_dirty = true;
        }
        if (s_audio_ready) {
            update_playback();
        }
        AudioTask_Unlock();

        update_screen_power(now);
        bool screen_on = atomic_load(&s_screen_on);
        if (screen_on && (s_dirty || MenuRenderer_IsAnimating())) {
            draw(now);
        }

        /* The input task wakes us early when something happens. */
        bool rest = can_rest(now);
        housekeeping_period_ms = rest ? RESTING_CHECK_MS : HOUSEKEEPING_MS;
        uint32_t wait_ms = rest ? RESTING_CHECK_MS
                         : !screen_on ? 250u
                         : MenuRenderer_IsAnimating() ? 0u : 100u;
        if (rest) {
            Sleep_Release();
        }
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait_ms));
        if (rest) {
            Sleep_Hold();
        }
    }
}

/* --- Start-up and FreeRTOS hooks -------------------------------------- */

int main(void) {
    if (HAL_Init() != HAL_OK) {
        Board_Fault();
    }
    Board_ClockInit();
    (void)platform_gpio_init();
    Board_StartWatchdog();

    if (xTaskCreate(app_task, "App", APP_STACK_WORDS, NULL, APP_PRIORITY, &s_app_task) != pdPASS) {
        Board_Fault();
    }
    vTaskStartScheduler();
    Board_Fault(); /* only reached if there was no memory for the idle task */
}

void vApplicationIdleHook(void) {
    __WFI();
}

void vApplicationMallocFailedHook(void) {
    Board_Fault();
}

void vApplicationStackOverflowHook(TaskHandle_t task, char *name) {
    (void)task;
    (void)name;
    Board_Fault();
}
