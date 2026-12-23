#include "ui_state.h"

#include "nuno/display.h"

#include <stdio.h>
#include <string.h>

#ifndef NUNO_VERSION
#define NUNO_VERSION "2.0"
#endif

/* --- Fixed menus ------------------------------------------------------ */

typedef struct {
    const char *text;
    RowAction action;
    int target; /* a MenuType, a Setting or a MusicListKind */
} Item;

/* For ROW_NOTHING, instead of a MusicListKind to count */
#define SHOWS_VERSION (-1)
#define SHOWS_NOTHING (-2)

/* In the order of the original. Some are only there at times: see main_item(). */
static const Item kMainItems[] = {
    { "Music", ROW_MENU, MENU_MUSIC },
    { "Cover Flow", ROW_MENU, MENU_COVER_FLOW },
    { "Photos", ROW_NOTHING, SHOWS_NOTHING },
    { "Videos", ROW_NOTHING, SHOWS_NOTHING },
    { "Extras", ROW_MENU, MENU_EXTRAS },
    { "Games", ROW_NOTHING, SHOWS_NOTHING },
    { "Settings", ROW_MENU, MENU_SETTINGS },
    { "Shuffle Songs", ROW_SHUFFLE_SONGS, 0 },
    { "Now Playing", ROW_MENU, MENU_NOW_PLAYING },
};

/* Only for looks, on the iPods that had them. */
static const Item kExtrasItems[] = {
    { "Clock", ROW_NOTHING, SHOWS_NOTHING },
    { "Contacts", ROW_NOTHING, SHOWS_NOTHING },
    { "Calendar", ROW_NOTHING, SHOWS_NOTHING },
    { "Notes", ROW_NOTHING, SHOWS_NOTHING },
    { "Games", ROW_NOTHING, SHOWS_NOTHING },
};

static const Item kMusicItems[] = {
    { "Playlists", ROW_LIST, MUSIC_LIST_PLAYLISTS },
    { "Artists", ROW_LIST, MUSIC_LIST_ARTISTS },
    { "Albums", ROW_LIST, MUSIC_LIST_ALBUMS },
    { "Songs", ROW_LIST, MUSIC_LIST_SONGS },
    { "Genres", ROW_LIST, MUSIC_LIST_GENRES },
    { "Composers", ROW_LIST, MUSIC_LIST_COMPOSERS },
};

static const Item kSettingsItems[] = {
    { "About", ROW_MENU, MENU_ABOUT },
    { NULL, ROW_SETTING, SETTING_SHUFFLE },
    { NULL, ROW_SETTING, SETTING_REPEAT },
    { NULL, ROW_SETTING, SETTING_VOLUME_LIMIT },
    { NULL, ROW_SETTING, SETTING_BACKLIGHT_TIMER },
    { NULL, ROW_SETTING, SETTING_BRIGHTNESS },
    { NULL, ROW_SETTING, SETTING_EQ },
    { NULL, ROW_SETTING, SETTING_SOUND_CHECK },
    { NULL, ROW_SETTING, SETTING_COLORS },
    { "Reset All Settings", ROW_MENU, MENU_RESET },
};

static const Item kResetItems[] = {
    { "Cancel", ROW_MENU, MENU_SETTINGS },
    { "Reset", ROW_RESET, 0 },
};

static const Item kAboutItems[] = {
    { "Songs", ROW_NOTHING, MUSIC_LIST_SONGS },
    { "Albums", ROW_NOTHING, MUSIC_LIST_ALBUMS },
    { "Artists", ROW_NOTHING, MUSIC_LIST_ARTISTS },
    { "Playlists", ROW_NOTHING, MUSIC_LIST_PLAYLISTS },
    { "Version", ROW_NOTHING, SHOWS_VERSION },
};

static const struct {
    const char *title;
    const Item *items;
    uint16_t count;
} kFixed[] = {
#define FIXED(title, items) { title, items, (uint16_t)(sizeof(items) / sizeof(items[0])) }
    [MENU_MAIN]     = FIXED("nuno", kMainItems),
    [MENU_EXTRAS]   = FIXED("Extras", kExtrasItems),
    [MENU_MUSIC]    = FIXED("Music", kMusicItems),
    [MENU_SETTINGS] = FIXED("Settings", kSettingsItems),
    [MENU_ABOUT]    = FIXED("About", kAboutItems),
    [MENU_RESET]    = FIXED("Reset Settings", kResetItems),
#undef FIXED
};

/* Settings with a few values change where they are; the others have a menu. */
static bool has_slider(Setting setting) {
    return setting == SETTING_VOLUME_LIMIT || setting == SETTING_BRIGHTNESS;
}

static bool has_choices(Setting setting) {
    return setting == SETTING_EQ || setting == SETTING_BACKLIGHT_TIMER;
}

/* --- Rows ------------------------------------------------------------- */

bool showsCovers(void) {
    return Display_GetActiveProfile()->screen.colorModel == DISPLAY_COLOR_RGB;
}

/* The item in a row of the main menu, or NULL past its end. */
static const Item *main_item(uint16_t row, bool loaded) {
    const MenuFeatures *features = &Display_GetActiveProfile()->features;
    const bool shown[] = {
        true, showsCovers(), features->photos, features->videos, features->extras, features->games,
        true, true, loaded, /* as in kMainItems */
    };
    for (size_t i = 0u; i < sizeof(shown) / sizeof(shown[0]); ++i) {
        if (shown[i] && row-- == 0u) {
            return &kMainItems[i];
        }
    }
    return NULL;
}

static uint16_t count_rows(const Menu *menu, bool loaded) {
    switch (menu->type) {
        case MENU_CHOICES:
            return (uint16_t)(Settings_Highest(menu->setting) - Settings_Lowest(menu->setting) + 1);
        case MENU_LIST:
        case MENU_COVER_FLOW:
            if (menu->list.count == 0u) {
                return 1u; /* which says so */
            }
            return (uint16_t)(menu->list.count + (menu->list.kind == MUSIC_LIST_ON_THE_GO));
        case MENU_SLIDER:
        case MENU_NOW_PLAYING:
            return 0u;
        case MENU_MAIN: {
            uint16_t count = 0u;
            while (main_item(count, loaded)) {
                count++;
            }
            return count;
        }
        default:
            return kFixed[menu->type].count;
    }
}

static MenuRow list_row(const Menu *menu, uint16_t index) {
    MenuRow row = { .action = ROW_NOTHING };
    if (menu->list.count == 0u) {
        row.text = (menu->list.kind == MUSIC_LIST_ON_THE_GO) ? "Hold center on a song" : "No Music";
    } else if (index == menu->list.count) {
        row.text = "Clear Playlist";
        row.action = ROW_CLEAR_LIST;
    } else {
        row.text = MusicList_Text(&menu->list, index);
        row.action = MusicList_IsPlayable(&menu->list) ? ROW_SONG : ROW_LIST;
        row.opens = (row.action == ROW_LIST);
        if (row.opens) {
            row.list = MusicList_Open(&menu->list, index);
        }
    }
    return row;
}

static MenuRow fixed_row(const Menu *menu, uint16_t index) {
    /* Now Playing is the last one, so if it is hidden the count leaves it out. */
    const Item *item = (menu->type == MENU_MAIN) ? main_item(index, true) : &kFixed[menu->type].items[index];
    MenuRow row = { .text = item->text, .action = item->action, .target = item->target };
    switch (item->action) {
        case ROW_MENU:
            row.opens = (menu->type != MENU_RESET);
            break;
        case ROW_LIST:
            row.list = MusicCatalog_List((MusicListKind)item->target);
            row.opens = true;
            break;
        case ROW_SETTING: {
            Setting setting = (Setting)item->target;
            int value = Settings_Get(setting);
            row.text = Settings_Name(setting);
            row.opens = has_slider(setting) || has_choices(setting);
            if (!row.opens) {
                snprintf(row.value, sizeof(row.value), "%s", Settings_ValueName(setting, value));
            }
            break;
        }
        case ROW_NOTHING:
            if (item->target == SHOWS_NOTHING) {
                break;
            }
            if (item->target == SHOWS_VERSION) {
                snprintf(row.value, sizeof(row.value), "%s", NUNO_VERSION);
            } else {
                snprintf(row.value, sizeof(row.value), "%u",
                         (unsigned)MusicCatalog_List((MusicListKind)item->target).count);
            }
            break;
        default:
            break;
    }
    return row;
}

MenuRow getMenuRow(const Menu *menu, uint16_t index) {
    if (index >= menu->itemCount) {
        return (MenuRow){ .text = "" };
    }
    if (menu->type == MENU_LIST || menu->type == MENU_COVER_FLOW) {
        return list_row(menu, index);
    }
    if (menu->type == MENU_CHOICES) {
        int value = Settings_Lowest(menu->setting) + index;
        return (MenuRow){
            .text = Settings_ValueName(menu->setting, value),
            .action = ROW_CHOICE,
            .target = value,
            .checked = Settings_Get(menu->setting) == value,
        };
    }
    return fixed_row(menu, index);
}

/* --- Moving around ---------------------------------------------------- */

Menu *currentMenu(UIState *state) {
    return &state->menus[state->depth - 1u];
}

const Menu *shownMenu(const UIState *state) {
    return &state->menus[state->depth - 1u];
}

static void push(UIState *state, Menu menu) {
    menu.itemCount = count_rows(&menu, state->track.loaded);
    if (state->depth < MAX_MENU_DEPTH) {
        state->depth++;
    }
    *currentMenu(state) = menu;
    state->slides++;
    state->slideDirection = 1;
}

static Menu titled(MenuType type, const char *title) {
    Menu menu = { .type = type };
    snprintf(menu.title, sizeof(menu.title), "%s", title);
    return menu;
}

void openMenu(UIState *state, MenuType type) {
    if (shownMenu(state)->type == type) {
        return;
    }
    if (type == MENU_COVER_FLOW) {
        openCoverFlow(state);
        return;
    }
    if (type == MENU_NOW_PLAYING) {
        state->view = VIEW_PROGRESS;
        state->scrubbing = false;
    }
    push(state, titled(type, (type == MENU_NOW_PLAYING) ? "Now Playing" : kFixed[type].title));
}

void openSetting(UIState *state, Setting setting) {
    if (has_slider(setting) || has_choices(setting)) {
        Menu menu = titled(has_slider(setting) ? MENU_SLIDER : MENU_CHOICES, Settings_Name(setting));
        menu.setting = setting;
        push(state, menu);
        if (has_choices(setting)) {
            scrollBy(state, Settings_Get(setting) - Settings_Lowest(setting));
        }
    }
}

void openList(UIState *state, const char *title, MusicList list) {
    Menu menu = titled(MENU_LIST, title);
    menu.list = list;
    push(state, menu);
}

void openCoverFlow(UIState *state) {
    Menu menu = titled(MENU_COVER_FLOW, "Cover Flow");
    menu.list = MusicCatalog_List(MUSIC_LIST_COVERS);
    if (state->track.loaded) {
        menu.selectedIndex = (uint16_t)MusicCatalog_Album(state->track.song);
    }
    push(state, menu);
}

void goBack(UIState *state) {
    if (state->depth > 1u) {
        state->depth--;
        state->slides++;
        state->slideDirection = -1;
        refreshMenus(state);
    }
}

void goToMainMenu(UIState *state) {
    if (state->depth > 1u) {
        state->depth = 2u;
        goBack(state);
    }
}

int visibleRows(void) {
    const UiMetrics *metrics = Display_GetMetrics();
    int rows = (DISPLAY_HEIGHT - metrics->edgeInset - metrics->titleBarHeight) / metrics->itemHeight;
    return (rows > 0) ? rows : 1;
}

void scrollBy(UIState *state, int rows) {
    Menu *menu = currentMenu(state);
    int selected = (int)menu->selectedIndex + rows;
    if (selected >= (int)menu->itemCount) {
        selected = (int)menu->itemCount - 1;
    }
    if (selected < 0) {
        selected = 0;
    }
    menu->selectedIndex = (uint16_t)selected;

    int visible = visibleRows();
    if (selected < (int)menu->scrollOffset) {
        menu->scrollOffset = (uint16_t)selected;
    } else if (selected >= (int)menu->scrollOffset + visible) {
        menu->scrollOffset = (uint16_t)(selected - visible + 1);
    }
}

void refreshMenus(UIState *state) {
    for (uint8_t i = 0u; i < state->depth; ++i) {
        Menu *menu = &state->menus[i];
        if (menu->type == MENU_LIST && menu->list.kind == MUSIC_LIST_ON_THE_GO) {
            menu->list = MusicCatalog_List(MUSIC_LIST_ON_THE_GO);
        }
        menu->itemCount = count_rows(menu, state->track.loaded);
    }
    scrollBy(state, 0); /* the selection may have been on a row that is gone */
}

void libraryChanged(UIState *state) {
    memset(&state->track, 0, sizeof(state->track));
    state->view = VIEW_PROGRESS;
    state->scrubbing = false;

    /* Go back to the last menu that does not depend on the music. */
    uint8_t depth = 1u;
    while (depth < state->depth && state->menus[depth].type != MENU_LIST &&
           state->menus[depth].type != MENU_COVER_FLOW &&
           state->menus[depth].type != MENU_NOW_PLAYING) {
        depth++;
    }
    state->depth = depth;
    refreshMenus(state);
}

/* --- Set-up ----------------------------------------------------------- */

void UIState_SetPlaybackHandler(UIState *state, PlayTrackHandler handler, void *context) {
    state->playTrackHandler = handler;
    state->playTrackContext = context;
}

void initUIState(UIState *state) {
    memset(state, 0, sizeof(*state));
    state->batteryLevel = 85u;
    push(state, titled(MENU_MAIN, kFixed[MENU_MAIN].title));
    state->slides = 0u;
}
