#ifndef NUNO_SETTINGS_H
#define NUNO_SETTINGS_H

#include <stdbool.h>
#include <stdint.h>

/*
 * What the user has chosen, kept while the player is off. Changing a setting
 * here only records it: see ui_tasks.c for what each one does.
 */

typedef enum {
    SETTING_VOLUME,          /* 0 to 100 */
    SETTING_VOLUME_LIMIT,    /* 5 to 100 */
    SETTING_SHUFFLE,         /* ShuffleMode */
    SETTING_REPEAT,          /* RepeatMode */
    SETTING_SOUND_CHECK,     /* off or on */
    SETTING_EQ,              /* a preset's number; 0 is off */
    SETTING_BRIGHTNESS,      /* 5 to 100 */
    SETTING_BACKLIGHT_TIMER, /* one of the choices in settings.c */
    SETTING_COLORS,          /* ColorChoice */
    SETTING_COUNT
} Setting;

typedef enum {
    COLORS_MODERN,  /* the device's own */
    COLORS_CLASSIC, /* dark on pale blue, like the iPod mini's screen */
    COLORS_DARK,
} ColorChoice;

/* Start from what was saved, or from the defaults. */
void Settings_Load(void);
/* Save if anything has changed since the last time. */
void Settings_Save(void);
bool Settings_Changed(void);
void Settings_Reset(void);

int Settings_Get(Setting setting);
void Settings_Set(Setting setting, int value); /* limited to what is allowed */
int Settings_Highest(Setting setting);
int Settings_Lowest(Setting setting);

const char *Settings_Name(Setting setting);
/* What to show for a value: a word, or NULL if it is just a number. */
const char *Settings_ValueName(Setting setting, int value);

uint32_t Settings_BacklightMs(void); /* UINT32_MAX for always on */

#endif /* NUNO_SETTINGS_H */
