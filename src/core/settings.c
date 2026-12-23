#include "nuno/settings.h"

#include "nuno/audio_eq.h"
#include "nuno/music_library.h"
#include "nuno/storage.h"

#include <string.h>

/* Raise this when a setting's number or meaning changes. */
#define SETTINGS_VERSION 1u

static const struct {
    const char *name;
    uint32_t ms;
} kBacklight[] = {
    { "2 Seconds", 2000u },   { "5 Seconds", 5000u },   { "10 Seconds", 10000u },
    { "15 Seconds", 15000u }, { "30 Seconds", 30000u }, { "Always On", UINT32_MAX },
};

typedef struct {
    uint8_t lowest;
    uint8_t highest;
    uint8_t normal;
} Range;

static const Range kRanges[SETTING_COUNT] = {
    [SETTING_VOLUME]          = { 0u, 100u, 50u },
    [SETTING_VOLUME_LIMIT]    = { 5u, 100u, 100u },
    [SETTING_SHUFFLE]         = { SHUFFLE_OFF, SHUFFLE_ALBUMS, SHUFFLE_OFF },
    [SETTING_REPEAT]          = { REPEAT_OFF, REPEAT_ALL, REPEAT_OFF },
    [SETTING_SOUND_CHECK]     = { 0u, 1u, 0u },
    [SETTING_EQ]              = { 0u, 255u, 0u }, /* the real limit is AudioEq_Count() */
    [SETTING_BRIGHTNESS]      = { 5u, 100u, 80u },
    [SETTING_BACKLIGHT_TIMER] = { 0u, sizeof(kBacklight) / sizeof(kBacklight[0]) - 1u, 3u },
    [SETTING_COLORS]          = { COLORS_MODERN, COLORS_DARK, COLORS_MODERN },
};

typedef struct {
    uint8_t version;
    uint8_t values[SETTING_COUNT];
} Saved;

static Saved s_now;
static Saved s_saved; /* what storage holds */

int Settings_Lowest(Setting setting) {
    return kRanges[setting].lowest;
}

int Settings_Highest(Setting setting) {
    return (setting == SETTING_EQ) ? (int)AudioEq_Count() - 1 : kRanges[setting].highest;
}

int Settings_Get(Setting setting) {
    return s_now.values[setting];
}

void Settings_Set(Setting setting, int value) {
    int lowest = Settings_Lowest(setting), highest = Settings_Highest(setting);
    s_now.values[setting] = (uint8_t)(value < lowest ? lowest : value > highest ? highest : value);
}

void Settings_Reset(void) {
    s_now.version = SETTINGS_VERSION;
    for (int i = 0; i < SETTING_COUNT; ++i) {
        s_now.values[i] = kRanges[i].normal;
    }
}

void Settings_Load(void) {
    Settings_Reset();
    Saved saved;
    if (Storage_Load(STORAGE_SETTINGS, &saved, sizeof(saved)) && saved.version == SETTINGS_VERSION) {
        for (int i = 0; i < SETTING_COUNT; ++i) {
            Settings_Set((Setting)i, saved.values[i]);
        }
    }
    s_saved = s_now;
}

bool Settings_Changed(void) {
    return memcmp(&s_now, &s_saved, sizeof(s_now)) != 0;
}

void Settings_Save(void) {
    if (Settings_Changed() && Storage_Save(STORAGE_SETTINGS, &s_now, sizeof(s_now))) {
        s_saved = s_now;
    }
}

const char *Settings_Name(Setting setting) {
    static const char *const names[SETTING_COUNT] = {
        [SETTING_VOLUME] = "Volume",           [SETTING_VOLUME_LIMIT] = "Volume Limit",
        [SETTING_SHUFFLE] = "Shuffle",         [SETTING_REPEAT] = "Repeat",
        [SETTING_SOUND_CHECK] = "Sound Check", [SETTING_EQ] = "EQ",
        [SETTING_BRIGHTNESS] = "Brightness",   [SETTING_BACKLIGHT_TIMER] = "Backlight Timer",
        [SETTING_COLORS] = "Colors",
    };
    return names[setting];
}

const char *Settings_ValueName(Setting setting, int value) {
    static const char *const shuffle[] = { "Off", "Songs", "Albums" };
    static const char *const repeat[] = { "Off", "One", "All" };
    static const char *const colors[] = { "Modern", "Classic", "Dark" };
    switch (setting) {
        case SETTING_SHUFFLE:         return shuffle[value];
        case SETTING_REPEAT:          return repeat[value];
        case SETTING_SOUND_CHECK:     return value ? "On" : "Off";
        case SETTING_EQ:              return AudioEq_Name((size_t)value);
        case SETTING_BACKLIGHT_TIMER: return kBacklight[value].name;
        case SETTING_COLORS:          return colors[value];
        default:                      return NULL;
    }
}

uint32_t Settings_BacklightMs(void) {
    return kBacklight[s_now.values[SETTING_BACKLIGHT_TIMER]].ms;
}
