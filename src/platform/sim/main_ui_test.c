#include "menu_renderer.h"
#include "ui_state.h"
#include "ui_tasks.h"
#include "nuno/display.h"
#include "nuno/device_profile.h"
#include "artwork.h"
#include "playing_memory.h"
#include "platform/sim/audio_controller.h"
#include "platform/sim/sim_window.h"
#include "platform/sim/storage_file.h"

#include "nuno/audio_pipeline.h"
#include "nuno/audio_task.h"
#include "nuno/music_library.h"
#include "nuno/settings.h"

#include <SDL2/SDL.h>

#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool leftDown;
    bool tracking;
    bool segmentCandidate;
    float lastAngle;
    float accumulated;
    uint8_t pendingButton;
    uint8_t activeButton;
    uint8_t heldButton; /* pressed for the menus, and still to be released */
    uint32_t downTime;
} WheelInteraction;

typedef struct {
    bool down;
    int startX;
    int startY;
    int lastX;
    int lastY;
    float scrollAccum;
    uint32_t downTime;
} TrackpadInteraction;

#define WHEEL_HOLD_MS 300U
#define TRACKPAD_TAP_MAX_MS 180U
#define TRACKPAD_TAP_MAX_MOVE 10
#define TRACKPAD_SCROLL_STEP 12.0f
#define TRACKPAD_ZONE_RATIO 0.25f

/* All input geometry comes from the active device profile's wheel layout. */
static const WheelLayout *wheel(void) {
    return &Display_GetActiveProfile()->wheel;
}

static SDL_Rect getTrackpadRect(void) {
    const WheelLayout *w = wheel();
    SDL_Rect rect = {
        w->centerX - w->outerRadius,
        w->centerY - w->outerRadius,
        w->outerRadius * 2,
        w->outerRadius * 2
    };
    return rect;
}

static bool pointInRect(int x, int y, SDL_Rect rect) {
    return x >= rect.x && x < rect.x + rect.w &&
           y >= rect.y && y < rect.y + rect.h;
}

static uint8_t mapTrackpadZone(int x, int y, SDL_Rect rect) {
    float relX = (float)(x - rect.x) / (float)rect.w;
    float relY = (float)(y - rect.y) / (float)rect.h;

    if (relY <= TRACKPAD_ZONE_RATIO) {
        return BUTTON_MENU;
    }
    if (relY >= (1.0f - TRACKPAD_ZONE_RATIO)) {
        return BUTTON_PLAY;
    }
    if (relX <= TRACKPAD_ZONE_RATIO) {
        return BUTTON_PREV;
    }
    if (relX >= (1.0f - TRACKPAD_ZONE_RATIO)) {
        return BUTTON_NEXT;
    }
    return 0;
}

/* 3G-style separate button row hit test (mirrors the layout in sim_window.c). */
static uint8_t mapButtonRow(int x, int y) {
    const WheelLayout *w = wheel();
    if (w->type != WHEEL_TOUCH_BUTTONS) {
        return 0;
    }
    static const uint8_t buttons[4] = { BUTTON_PREV, BUTTON_MENU, BUTTON_PLAY, BUTTON_NEXT };
    int slotW = (w->buttonRowHalfSpan * 2) / 4;
    int left = w->centerX - w->buttonRowHalfSpan;
    if (y < w->buttonRowY - 14 || y > w->buttonRowY + 14) {
        return 0;
    }
    for (int i = 0; i < 4; ++i) {
        if (x >= left + i * slotW && x < left + (i + 1) * slotW) {
            return buttons[i];
        }
    }
    return 0;
}

static float normalizeAngle(float radians) {
    if (radians < 0.0f) {
        radians += 2.0f * (float)M_PI;
    }
    if (radians >= 2.0f * (float)M_PI) {
        radians -= 2.0f * (float)M_PI;
    }
    return radians;
}

static uint8_t angleToButton(float radians) {
    float degrees = normalizeAngle(radians) * 180.0f / (float)M_PI;

    if (degrees >= 45.0f && degrees < 135.0f) {
        return BUTTON_MENU;
    }
    if (degrees >= 135.0f && degrees < 225.0f) {
        return BUTTON_PREV;
    }
    if (degrees >= 225.0f && degrees < 315.0f) {
        return BUTTON_PLAY;
    }
    return BUTTON_NEXT;
}

static uint8_t keyToButton(SDL_Keycode key) {
    switch (key) {
        case SDLK_LEFT:
        case SDLK_BACKSPACE:
        case SDLK_ESCAPE:
            return BUTTON_MENU;
        case SDLK_RIGHT:
        case SDLK_n:
            return BUTTON_NEXT;
        case SDLK_p:
            return BUTTON_PREV;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            return BUTTON_CENTER;
        case SDLK_SPACE:
            return BUTTON_PLAY;
        default:
            return 0;
    }
}

static void handleKeyDown(SDL_Keycode key, bool repeat, uint32_t currentTime) {
    if (key == SDLK_UP || key == SDLK_k) {
        handleRotation(-1, currentTime);
    } else if (key == SDLK_DOWN || key == SDLK_j) {
        handleRotation(1, currentTime);
    } else if (!repeat && keyToButton(key) != 0) {
        handleButtonPress(keyToButton(key), currentTime);
    }
}

/* A press and a release at once, for clicks that have already ended. */
static void clickButton(uint8_t button, uint32_t currentTime) {
    handleButtonPress(button, currentTime);
    handleButtonRelease(button, currentTime);
}

static float pointAngle(int x, int y) {
    const WheelLayout *w = wheel();
    float dx = (float)x - (float)w->centerX;
    float dy = (float)y - (float)w->centerY;
    return atan2f(-dy, dx);
}

static float pointDistance(int x, int y) {
    const WheelLayout *w = wheel();
    float dx = (float)x - (float)w->centerX;
    float dy = (float)y - (float)w->centerY;
    return sqrtf(dx * dx + dy * dy);
}

static void handleMouseButtonDown(const SDL_MouseButtonEvent *buttonEvent,
                                  WheelInteraction *wheelState,
                                  uint32_t currentTime) {
    if (buttonEvent->button != SDL_BUTTON_LEFT) {
        return;
    }

    wheelState->leftDown = true;
    wheelState->tracking = false;
    wheelState->segmentCandidate = false;
    wheelState->accumulated = 0.0f;
    wheelState->pendingButton = 0;
    wheelState->heldButton = 0;
    wheelState->downTime = currentTime;

    /* Devices with a separate button row (3G): test the row first. */
    uint8_t rowButton = mapButtonRow(buttonEvent->x, buttonEvent->y);
    if (rowButton != 0) {
        wheelState->pendingButton = rowButton;
        wheelState->activeButton = rowButton;
        wheelState->segmentCandidate = true;
        return;
    }

    const WheelLayout *w = wheel();
    float distance = pointDistance(buttonEvent->x, buttonEvent->y);
    if (distance <= (float)w->innerRadius) {
        wheelState->pendingButton = BUTTON_CENTER;
        wheelState->activeButton = BUTTON_CENTER;
        return;
    }

    if (distance <= (float)w->outerRadius) {
        float angle = pointAngle(buttonEvent->x, buttonEvent->y);
        wheelState->tracking = true;
        wheelState->segmentCandidate = (w->type != WHEEL_TOUCH_BUTTONS);
        wheelState->lastAngle = angle;
        wheelState->pendingButton = (w->type != WHEEL_TOUCH_BUTTONS) ? angleToButton(angle) : 0;
        wheelState->activeButton = wheelState->pendingButton;
        return;
    }

    wheelState->activeButton = 0;
}

static void handleMouseMotion(const SDL_MouseMotionEvent *motionEvent,
                              WheelInteraction *wheelState,
                              uint32_t currentTime) {
    if (!wheelState->leftDown || !wheelState->tracking) {
        return;
    }

    float angle = pointAngle(motionEvent->x, motionEvent->y);
    float delta = angle - wheelState->lastAngle;

    if (delta > (float)M_PI) {
        delta -= 2.0f * (float)M_PI;
    } else if (delta < -(float)M_PI) {
        delta += 2.0f * (float)M_PI;
    }

    wheelState->lastAngle = angle;
    wheelState->accumulated += delta;

    if (wheelState->segmentCandidate) {
        if (fabsf(wheelState->accumulated) > 0.12f) {
            wheelState->segmentCandidate = false;
            wheelState->pendingButton = 0;
            if (wheelState->activeButton != BUTTON_CENTER) {
                wheelState->activeButton = 0;
            }
        } else {
            uint8_t nextButton = angleToButton(angle);
            if (nextButton != wheelState->pendingButton) {
                wheelState->pendingButton = nextButton;
                wheelState->activeButton = nextButton;
            }
        }
    }

    const float rotationStep = 0.25f; // ~14 degrees per tick
    while (wheelState->accumulated <= -rotationStep) {
        handleRotation(1, currentTime);
        wheelState->accumulated += rotationStep;
        wheelState->activeButton = 0;
    }
    while (wheelState->accumulated >= rotationStep) {
        handleRotation(-1, currentTime);
        wheelState->accumulated -= rotationStep;
        wheelState->activeButton = 0;
    }
}

/* A click might still turn into a turn of the wheel. Once it has rested in one
 * place for a moment, it is a button being held. */
static void handleMouseHold(WheelInteraction *wheelState, uint32_t currentTime) {
    if (wheelState->leftDown && wheelState->heldButton == 0 && wheelState->pendingButton != 0 &&
        currentTime - wheelState->downTime >= WHEEL_HOLD_MS) {
        wheelState->heldButton = wheelState->pendingButton;
        wheelState->tracking = false;
        handleButtonPress(wheelState->heldButton, wheelState->downTime);
    }
}

static void handleMouseButtonUp(const SDL_MouseButtonEvent *buttonEvent,
                                WheelInteraction *wheelState,
                                uint32_t currentTime) {
    if (buttonEvent->button != SDL_BUTTON_LEFT || !wheelState->leftDown) {
        return;
    }

    wheelState->leftDown = false;
    uint8_t buttonToFire = 0;
    const WheelLayout *w = wheel();

    float distance = pointDistance(buttonEvent->x, buttonEvent->y);
    if (wheelState->pendingButton == BUTTON_CENTER) {
        if (distance <= (float)w->innerRadius) {
            buttonToFire = BUTTON_CENTER;
        }
    } else if (wheelState->segmentCandidate && wheelState->pendingButton != 0) {
        if (w->type == WHEEL_TOUCH_BUTTONS) {
            /* Confirm the release is still over the same row button. */
            if (mapButtonRow(buttonEvent->x, buttonEvent->y) == wheelState->pendingButton) {
                buttonToFire = wheelState->pendingButton;
            }
        } else if (distance >= (float)(w->innerRadius - 6) &&
                   distance <= (float)(w->outerRadius + 6)) {
            buttonToFire = wheelState->pendingButton;
        }
    }

    if (wheelState->heldButton != 0) {
        handleButtonRelease(wheelState->heldButton, currentTime);
        wheelState->heldButton = 0;
    } else if (buttonToFire != 0) {
        clickButton(buttonToFire, currentTime);
    }

    wheelState->tracking = false;
    wheelState->segmentCandidate = false;
    wheelState->pendingButton = 0;
    wheelState->activeButton = 0;
    wheelState->accumulated = 0.0f;
}

static void handleTrackpadMouseButtonDown(const SDL_MouseButtonEvent *buttonEvent,
                                          TrackpadInteraction *trackpad,
                                          uint32_t currentTime) {
    SDL_Rect rect = getTrackpadRect();
    if (buttonEvent->button == SDL_BUTTON_RIGHT) {
        clickButton(BUTTON_CENTER, currentTime);
        return;
    }
    if (buttonEvent->button != SDL_BUTTON_LEFT) {
        return;
    }
    if (!pointInRect(buttonEvent->x, buttonEvent->y, rect)) {
        return;
    }

    trackpad->down = true;
    trackpad->startX = buttonEvent->x;
    trackpad->startY = buttonEvent->y;
    trackpad->lastX = buttonEvent->x;
    trackpad->lastY = buttonEvent->y;
    trackpad->scrollAccum = 0.0f;
    trackpad->downTime = currentTime;
}

static void handleTrackpadMouseMotion(const SDL_MouseMotionEvent *motionEvent,
                                      TrackpadInteraction *trackpad,
                                      uint32_t currentTime) {
    if (!trackpad->down) {
        return;
    }

    int dy = motionEvent->y - trackpad->lastY;
    trackpad->lastX = motionEvent->x;
    trackpad->lastY = motionEvent->y;

    if (dy == 0) {
        return;
    }

    trackpad->scrollAccum += (float)dy;
    while (trackpad->scrollAccum >= TRACKPAD_SCROLL_STEP) {
        handleRotation(1, currentTime);
        trackpad->scrollAccum -= TRACKPAD_SCROLL_STEP;
    }
    while (trackpad->scrollAccum <= -TRACKPAD_SCROLL_STEP) {
        handleRotation(-1, currentTime);
        trackpad->scrollAccum += TRACKPAD_SCROLL_STEP;
    }
}

static void handleTrackpadMouseButtonUp(const SDL_MouseButtonEvent *buttonEvent,
                                        TrackpadInteraction *trackpad,
                                        uint32_t currentTime) {
    if (buttonEvent->button != SDL_BUTTON_LEFT || !trackpad->down) {
        return;
    }

    trackpad->down = false;
    uint32_t duration = currentTime - trackpad->downTime;
    int dx = trackpad->lastX - trackpad->startX;
    int dy = trackpad->lastY - trackpad->startY;
    if (dx < 0) dx = -dx;
    if (dy < 0) dy = -dy;

    if (duration <= TRACKPAD_TAP_MAX_MS && dx <= TRACKPAD_TAP_MAX_MOVE && dy <= TRACKPAD_TAP_MAX_MOVE) {
        SDL_Rect rect = getTrackpadRect();
        uint8_t button = mapTrackpadZone(trackpad->startX, trackpad->startY, rect);
        if (button != 0U) {
            clickButton(button, currentTime);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Device selection                                                   */
/* ------------------------------------------------------------------ */

static void printDeviceList(void) {
    printf("Available devices (--device <id>):\n");
    for (size_t i = 0; i < DeviceProfiles_Count(); ++i) {
        const DeviceProfile *p = DeviceProfiles_Get(i);
        printf("  %-14s %s\n", p->id, p->displayName);
    }
}

static size_t indexOfProfile(const DeviceProfile *profile) {
    for (size_t i = 0; i < DeviceProfiles_Count(); ++i) {
        if (DeviceProfiles_Get(i) == profile) {
            return i;
        }
    }
    return 0;
}

static void switchDevice(size_t index, UIState *state, WheelInteraction *wheelState, TrackpadInteraction *trackpad) {
    const DeviceProfile *p = DeviceProfiles_Get(index);
    if (!p) {
        return;
    }
    if (!SimWindow_Open(p)) {
        fprintf(stderr, "Failed to switch to device %s\n", p->id);
        return;
    }
    MenuRenderer_Init();
    AudioTask_Lock();
    applySettings(); /* each screen has its own colours */
    AudioTask_Unlock();
    goToMainMenu(state);
    refreshMenus(state);
    memset(wheelState, 0, sizeof(*wheelState));
    memset(trackpad, 0, sizeof(*trackpad));
    printf("Device: %s (%s, %dx%d)\n", p->displayName, p->id,
           p->screen.width, p->screen.height);
}

/* ------------------------------------------------------------------ */
/* Album covers                                                       */
/* ------------------------------------------------------------------ */

static SDL_sem *g_artworkWanted;
static SDL_atomic_t g_artworkQuit;

static void wakeArtwork(void) {
    SDL_SemPost(g_artworkWanted);
}

static int artworkThread(void *context) {
    (void)context;
    while (SDL_SemWait(g_artworkWanted) == 0 && !SDL_AtomicGet(&g_artworkQuit)) {
        while (Artwork_Work()) {
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* On the disc dock                                                   */
/* ------------------------------------------------------------------ */

/* dock/sim's nuno-rip writes what the real dock would tell the player over USB. */
typedef struct {
    const char *path;      /* or NULL */
    const char *music;
    uint32_t looked;
    RipStatus rip;
    bool shown;
} Dock;

static void followDock(Dock *dock, UIState *state, uint32_t now) {
    if (!dock->path || now - dock->looked < 100U) {
        return;
    }
    dock->looked = now;
    uint8_t data[sizeof(RipStatus) + 1U];
    RipStatus rip = {0};
    FILE *file = fopen(dock->path, "rb");
    if (!file) {
        dock->shown = false;
        return;
    }
    size_t size = fread(data, 1, sizeof(data), file);
    fclose(file);
    if (!RipStatus_Read(&rip, data, size) || memcmp(&rip, &dock->rip, sizeof(rip)) == 0) {
        return;
    }
    bool finished = rip.stage >= RIP_STAGE_DONE && dock->rip.stage < RIP_STAGE_DONE && dock->shown;
    dock->rip = rip;
    dock->shown = true;
    if (finished) { /* the player has its card back */
        AudioTask_Lock();
        PlayingMemory_Save();
        (void)AudioPipeline_Stop();
        AudioTask_Unlock();
        SimAudio_LoadLibrary(state, dock->music);
    }
}

/* ------------------------------------------------------------------ */
/* Scripted input, for screenshots                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    const char *next;      /* the rest of the script, or NULL */
    const char *shotPath;
    int shots;
    uint32_t waitUntil;
    uint8_t held;
} Script;

static void saveShot(Script *script) {
    char path[1024];
    const char *dot = strrchr(script->shotPath, '.');
    int stem = dot ? (int)(dot - script->shotPath) : (int)strlen(script->shotPath);
    snprintf(path, sizeof(path), "%.*s-%d%s", stem, script->shotPath, ++script->shots, dot ? dot : "");
    printf("Screenshot %s: %s\n", path, SimWindow_SaveScreenshot(path) ? "saved" : "FAILED");
}

/* One step per frame. False at the end. */
static bool runScript(Script *script, uint32_t now) {
    static const struct {
        char key;
        uint8_t button;
    } keys[] = { { 'c', BUTTON_CENTER }, { 'm', BUTTON_MENU }, { 'p', BUTTON_PLAY },
                 { '>', BUTTON_NEXT },   { '<', BUTTON_PREV } };
    if ((int32_t)(now - script->waitUntil) < 0) {
        return true;
    }
    if (script->held) {
        handleButtonRelease(script->held, now);
        script->held = 0;
        return true;
    }
    char key = *script->next;
    if (key == '\0') {
        return false;
    }
    script->next++;
    bool hold = (key == '!' && *script->next != '\0');
    if (hold) {
        key = *script->next++;
    }
    if (key == 'u' || key == 'd') {
        handleRotation(key == 'd' ? 1 : -1, now);
    } else if (key == '.') {
        script->waitUntil = now + 100U;
    } else if (key == 's' && script->shotPath) {
        saveShot(script);
    }
    for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        if (keys[i].key != key) {
            continue;
        }
        if (hold) {
            handleButtonPress(keys[i].button, now);
            script->held = keys[i].button;
            script->waitUntil = now + 1000U;
        } else {
            clickButton(keys[i].button, now);
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */

static void printUsage(void) {
    printf("nuno-sim [--device <id>] [--music <folder>] [--keys <script> [--shot <file.bmp>]]\n"
           "  --list           list the devices\n"
           "  --shot <file>    save a picture of the window and quit; with --keys, one per 's'\n"
           "  --keys <script>  c m p > < for the buttons, ! before one to hold it, d u to turn\n"
           "                   the wheel, . to wait a tenth of a second, s to take a picture\n"
           "  --dock <file>    show what the disc dock is doing, as written by nuno-rip --status\n"
           "Settings are only remembered without --shot and --keys.\n");
    printDeviceList();
}

int main(int argc, char **argv) {
    const DeviceProfile *startProfile = DeviceProfiles_Default();
    const char *musicPath = NULL; /* the bundled samples */
    Script script = { NULL, NULL, 0, 0, 0 };
    Dock dock = {0};

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--list") == 0) {
            printDeviceList();
            return 0;
        }
        const char *value = (i + 1 < argc) ? argv[i + 1] : NULL;
        if (value && strcmp(argv[i], "--shot") == 0) {
            script.shotPath = value;
        } else if (value && strcmp(argv[i], "--keys") == 0) {
            script.next = value;
        } else if (value && strcmp(argv[i], "--music") == 0) {
            musicPath = value;
            dock.music = value;
        } else if (value && strcmp(argv[i], "--dock") == 0) {
            dock.path = value;
        } else if (value && strcmp(argv[i], "--device") == 0) {
            startProfile = DeviceProfiles_FindById(value);
            if (!startProfile) {
                fprintf(stderr, "Unknown device '%s'.\n", value);
                printDeviceList();
                return 1;
            }
        } else {
            printUsage();
            return 1;
        }
        i++;
    }
    if (script.shotPath && !script.next) {
        script.next = "s";
    }
    const bool scripted = script.next != NULL;

    if (!SimWindow_Open(startProfile)) {
        return 1;
    }
    printf("Device: %s (%s, %dx%d). Use [ and ] to cycle generations.\n",
           startProfile->displayName, startProfile->id,
           startProfile->screen.width, startProfile->screen.height);

    char *prefs = scripted ? NULL : SDL_GetPrefPath("nuno", "simulator");
    StorageFile_SetFolder(prefs);
    Settings_Load();

    UIState uiState;
    initUIState(&uiState);
    MenuRenderer_Init();

    if (SimAudio_Init()) {
        UIState_SetPlaybackHandler(&uiState, SimAudio_PlayTrack, NULL);
    } else {
        fprintf(stderr, "No audio, so nothing can be played.\n");
    }
    MusicLibrary_StirRandom((uint32_t)SDL_GetPerformanceCounter());
    SimAudio_LoadLibrary(&uiState, musicPath);

    g_artworkWanted = SDL_CreateSemaphore(0);
    SDL_Thread *artwork = SDL_CreateThread(artworkThread, "artwork", NULL);
    if (artwork) {
        Artwork_SetWake(wakeArtwork);
    }

    bool running = true;
    SDL_Event event;
    WheelInteraction wheelState = {0};
    TrackpadInteraction trackpad = {0};
    bool trackpad_mode = false;
    size_t deviceIndex = indexOfProfile(startProfile);

    while (running) {
        uint32_t currentTime = SDL_GetTicks();

        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_QUIT:
                    running = false;
                    break;
                case SDL_KEYDOWN: {
                    SDL_Keycode sym = event.key.keysym.sym;
                    bool repeat = event.key.repeat != 0;
                    if (sym == SDLK_t && !repeat) {
                        trackpad_mode = !trackpad_mode;
                        memset(&trackpad, 0, sizeof(trackpad));
                        memset(&wheelState, 0, sizeof(wheelState));
                        printf("Trackpad mode: %s\n", trackpad_mode ? "ON" : "OFF");
                    } else if (sym == SDLK_RIGHTBRACKET && !repeat) {
                        deviceIndex = (deviceIndex + 1) % DeviceProfiles_Count();
                        switchDevice(deviceIndex, &uiState, &wheelState, &trackpad);
                    } else if (sym == SDLK_LEFTBRACKET && !repeat) {
                        deviceIndex = (deviceIndex + DeviceProfiles_Count() - 1) % DeviceProfiles_Count();
                        switchDevice(deviceIndex, &uiState, &wheelState, &trackpad);
                    } else {
                        handleKeyDown(sym, repeat, currentTime);
                    }
                    break;
                }
                case SDL_KEYUP:
                    if (keyToButton(event.key.keysym.sym) != 0) {
                        handleButtonRelease(keyToButton(event.key.keysym.sym), currentTime);
                    }
                    break;
                case SDL_MOUSEBUTTONDOWN:
                    if (trackpad_mode) {
                        handleTrackpadMouseButtonDown(&event.button, &trackpad, currentTime);
                    } else {
                        handleMouseButtonDown(&event.button, &wheelState, currentTime);
                    }
                    break;
                case SDL_MOUSEBUTTONUP:
                    if (trackpad_mode) {
                        handleTrackpadMouseButtonUp(&event.button, &trackpad, currentTime);
                    } else {
                        handleMouseButtonUp(&event.button, &wheelState, currentTime);
                    }
                    break;
                case SDL_MOUSEMOTION:
                    if (trackpad_mode) {
                        handleTrackpadMouseMotion(&event.motion, &trackpad, currentTime);
                    } else if (event.motion.state & SDL_BUTTON_LMASK) {
                        handleMouseMotion(&event.motion, &wheelState, currentTime);
                    }
                    break;
                case SDL_MOUSEWHEEL:
                    if (event.wheel.y > 0) {
                        handleRotation(-1, currentTime);
                    } else if (event.wheel.y < 0) {
                        handleRotation(1, currentTime);
                    }
                    break;
                default:
                    break;
            }
        }
        handleMouseHold(&wheelState, currentTime);

        followDock(&dock, &uiState, currentTime);
        if (dock.shown && discardInput() && dock.rip.stage >= RIP_STAGE_DONE) {
            dock.shown = false; /* a touch clears the result, and only that */
        }
        SimAudio_UpdateUI(&uiState, currentTime);
        (void)Artwork_TakeNews(); /* every frame is drawn anyway */
        if (dock.shown) {
            MenuRenderer_RenderRip(&uiState, &dock.rip, currentTime);
        } else {
            MenuRenderer_Render(&uiState, currentTime);
        }
        SimWindow_Show(wheelState.leftDown ? wheelState.activeButton : 0);
        if (scripted && !runScript(&script, currentTime)) {
            running = false;
        }
        SDL_Delay(8);
    }

    if (!scripted) {
        AudioTask_Lock();
        PlayingMemory_Save();
        AudioTask_Unlock();
        Settings_Save();
    }
    Artwork_Stop();
    SDL_AtomicSet(&g_artworkQuit, 1);
    wakeArtwork();
    SDL_WaitThread(artwork, NULL);
    SDL_DestroySemaphore(g_artworkWanted);
    SimAudio_Shutdown();
    SimWindow_Close();
    SDL_free(prefs);
    SDL_Quit();
    return 0;
}
