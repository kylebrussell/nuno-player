#include "ui_state.h"
#include "menu_items.h"

#include <string.h>
#include <stdio.h>

static void populateMenu(UIState *state, const MenuPlace *place);
static void pushMenu(UIState *state, MenuType type);
static void pushList(UIState *state, const char *title, MusicList list);

static void copyText(char *out, size_t size, const char *text) {
    strncpy(out, text, size - 1);
    out[size - 1] = '\0';
}

/* Append one entry to a menu being built, respecting MAX_MENU_ITEMS. */
static void addMenuItem(UIState *state, const char *text,
                        bool selectable, MenuType submenu) {
    uint16_t i = state->currentMenu.itemCount;
    if (i >= MAX_MENU_ITEMS) {
        return;
    }
    copyText(state->currentMenu.items[i].text, MAX_ITEM_LENGTH, text);
    state->currentMenu.items[i].selectable = selectable;
    state->currentMenu.items[i].submenu = submenu;
    state->currentMenu.itemCount = (uint16_t)(i + 1);
}

void UIState_SetPlaybackHandler(UIState *state,
                                PlayTrackHandler handler,
                                void *context) {
    if (!state) {
        return;
    }

    state->playTrackHandler = handler;
    state->playTrackContext = context;
}

static void clearTrack(UIState *state) {
    copyText(state->currentTrackTitle, MAX_TITLE_LENGTH, "Nothing Playing");
    state->currentArtist[0] = '\0';
    state->currentAlbum[0] = '\0';
    state->currentTrackTime = 0;
    state->totalTrackTime = 0;
    state->isPlaying = false;
}

void initUIState(UIState *state) {
    if (!state) {
        return;
    }

    memset(state, 0, sizeof(UIState));
    state->batteryLevel = 85;
    state->volume = 50;
    clearTrack(state);
    pushMenu(state, MENU_MAIN);
}

static void playRow(UIState *state, size_t row) {
    const MusicList list = state->currentMenu.list;
    if (!state->playTrackHandler ||
        !state->playTrackHandler(state->playTrackContext, &list, row)) {
        return;
    }

    MusicLibraryTrack track;
    if (MusicCatalog_GetTrack(MusicList_Track(&list, row), &track)) {
        copyText(state->currentTrackTitle, MAX_TITLE_LENGTH, track.title);
        copyText(state->currentArtist, MAX_TITLE_LENGTH, track.artist);
        copyText(state->currentAlbum, MAX_TITLE_LENGTH, track.album);
        state->totalTrackTime = (uint16_t)track.duration_seconds;
        state->currentTrackTime = 0;
    }
    state->isPlaying = true;
    pushMenu(state, MENU_NOW_PLAYING);
}

void selectMenuItem(UIState *state) {
    if (!state || state->currentMenu.itemCount == 0) {
        return;
    }

    uint16_t index = state->currentMenu.selectedIndex;
    if (state->currentMenuType == MENU_LIST) {
        const MusicList list = state->currentMenu.list;
        if (list.count == 0U) {
            return; /* the row that says there is no music */
        }
        if (MusicList_IsPlayable(&list)) {
            playRow(state, index);
        } else {
            pushList(state, MusicList_Text(&list, index), MusicList_Open(&list, index));
        }
        return;
    }

    const MenuItem item = state->currentMenu.items[index];
    if (!item.selectable) {
        return;
    }
    if (item.submenu == MENU_LIST) {
        pushList(state, item.text, MusicCatalog_List(item.list));
    } else if (item.submenu != state->currentMenuType) {
        pushMenu(state, item.submenu);
    }
}

void scrollBy(UIState *state, int rows) {
    if (!state || state->currentMenu.itemCount == 0) {
        return;
    }

    Menu *menu = &state->currentMenu;
    int selected = (int)menu->selectedIndex + rows;
    if (selected < 0) {
        selected = 0;
    } else if (selected >= (int)menu->itemCount) {
        selected = (int)menu->itemCount - 1;
    }
    menu->selectedIndex = (uint16_t)selected;

    int visibleSlots = (DISPLAY_HEIGHT - EDGE_INSET - TITLE_BAR_HEIGHT) / ITEM_HEIGHT;
    if (visibleSlots < 1) {
        visibleSlots = 1;
    }
    if (selected < (int)menu->scrollOffset) {
        menu->scrollOffset = (uint16_t)selected;
    } else if (selected >= (int)menu->scrollOffset + visibleSlots) {
        menu->scrollOffset = (uint16_t)(selected - visibleSlots + 1);
    }
}

void scrollUp(UIState *state) {
    scrollBy(state, -1);
}

void scrollDown(UIState *state) {
    scrollBy(state, 1);
}

MenuRow getMenuRow(const UIState *state, uint16_t index) {
    const Menu *menu = &state->currentMenu;
    if (state->currentMenuType == MENU_LIST) {
        if (menu->list.count == 0U) {
            return (MenuRow){ .text = "No Music" };
        }
        return (MenuRow){
            .text = MusicList_Text(&menu->list, index),
            .selectable = true,
            .opens = !MusicList_IsPlayable(&menu->list),
        };
    }
    const MenuItem *item = &menu->items[index];
    return (MenuRow){
        .text = item->text,
        .selectable = item->selectable,
        .opens = item->submenu != MENU_NOW_PLAYING,
    };
}

void goBack(UIState *state) {
    if (!state || state->navigationDepth <= 1) {
        return;
    }

    state->navigationDepth--;
    const MenuPlace *place = &state->navigationStack[state->navigationDepth - 1];
    populateMenu(state, place);
    state->currentMenu.selectedIndex = place->selectedIndex;
    state->currentMenu.scrollOffset = place->scrollOffset;
    scrollBy(state, 0); /* in case the menu or the screen has changed since */
}

void navigateToMenu(UIState *state, MenuType menuType) {
    if (!state) {
        return;
    }

    if (state->currentMenuType == menuType) {
        return;
    }

    pushMenu(state, menuType);
}

void libraryChanged(UIState *state) {
    if (!state) {
        return;
    }
    clearTrack(state);

    /* Go back to the last menu that does not depend on the music. */
    uint8_t depth = 1U;
    while (depth < state->navigationDepth && state->navigationStack[depth].type != MENU_LIST) {
        depth++;
    }
    if (depth < state->navigationDepth) {
        state->navigationDepth = (uint8_t)(depth + 1U);
        goBack(state);
    } else if (state->currentMenuType == MENU_MUSIC || state->currentMenuType == MENU_NOW_PLAYING) {
        uint16_t selected = state->currentMenu.selectedIndex;
        uint16_t offset = state->currentMenu.scrollOffset;
        populateMenu(state, &state->navigationStack[state->navigationDepth - 1]);
        state->currentMenu.selectedIndex = selected;
        state->currentMenu.scrollOffset = offset;
    }
}

static void push(UIState *state, const MenuPlace *place) {
    if (state->navigationDepth > 0) {
        MenuPlace *here = &state->navigationStack[state->navigationDepth - 1];
        here->selectedIndex = state->currentMenu.selectedIndex;
        here->scrollOffset = state->currentMenu.scrollOffset;
    }
    if (state->navigationDepth < MAX_MENU_DEPTH) {
        state->navigationDepth++;
    }
    state->navigationStack[state->navigationDepth - 1] = *place;
    populateMenu(state, place);
}

static void pushMenu(UIState *state, MenuType type) {
    MenuPlace place = { .type = type };
    push(state, &place);
}

static void pushList(UIState *state, const char *title, MusicList list) {
    MenuPlace place = { .type = MENU_LIST, .list = list };
    copyText(place.title, sizeof(place.title), title);
    push(state, &place);
}

static void populateMenu(UIState *state, const MenuPlace *place) {
    const MenuType type = place->type;
    state->currentMenuType = type;
    state->currentMenu.selectedIndex = 0;
    state->currentMenu.scrollOffset = 0;
    state->currentMenu.itemCount = 0;

    const char *title = "Menu";

    switch (type) {
        case MENU_MAIN: {
            /*
             * Build the main menu from the active device profile so each iPod
             * generation shows its authentic entries: Music/Settings/Now Playing
             * are universal, while Photos/Videos/Extras/Games appear per the
             * profile's MenuFeatures. Order mirrors the real menus (media first,
             * Extras, then Settings, with Now Playing pinned last).
             */
            const DeviceProfile *p = Display_GetActiveProfile();
            title = "NUNO";

            addMenuItem(state, "Music", true, MENU_MUSIC);
            if (p && p->features.photos) {
                addMenuItem(state, "Photos", false, MENU_PHOTOS);
            }
            if (p && p->features.videos) {
                addMenuItem(state, "Videos", false, MENU_MAIN);
            }
            if (p && p->features.extras) {
                /* MENU_PHOTOS currently renders the Extras list. */
                addMenuItem(state, "Extras", true, MENU_PHOTOS);
            }
            if (p && p->features.games) {
                addMenuItem(state, "Games", false, MENU_MAIN);
            }
            addMenuItem(state, "Settings", true, MENU_SETTINGS);
            addMenuItem(state, "Now Playing", true, MENU_NOW_PLAYING);
            break;
        }
        case MENU_MUSIC: {
            static const struct {
                const char *text;
                MusicListKind kind;
            } lists[] = {
                { "Artists", MUSIC_LIST_ARTISTS },
                { "Albums", MUSIC_LIST_ALBUMS },
                { "Songs", MUSIC_LIST_SONGS },
            };
            title = "Music";
            state->currentMenu.itemCount = NUM_MUSIC_MENU_ITEMS;
            for (uint8_t i = 0; i < state->currentMenu.itemCount; ++i) {
                strncpy(state->currentMenu.items[i].text, MUSIC_MENU_ITEMS[i], MAX_ITEM_LENGTH - 1);
                state->currentMenu.items[i].text[MAX_ITEM_LENGTH - 1] = '\0';
                state->currentMenu.items[i].selectable = false;
                state->currentMenu.items[i].submenu = MENU_MUSIC;
                for (size_t j = 0; j < sizeof(lists) / sizeof(lists[0]); ++j) {
                    if (strcmp(MUSIC_MENU_ITEMS[i], lists[j].text) == 0) {
                        state->currentMenu.items[i].selectable = true;
                        state->currentMenu.items[i].submenu = MENU_LIST;
                        state->currentMenu.items[i].list = lists[j].kind;
                    }
                }
            }
            break;
        }
        case MENU_SETTINGS:
            title = "Settings";
            state->currentMenu.itemCount = NUM_SETTINGS_MENU_ITEMS;
            for (uint8_t i = 0; i < state->currentMenu.itemCount; ++i) {
                strncpy(state->currentMenu.items[i].text, SETTINGS_MENU_ITEMS[i], MAX_ITEM_LENGTH - 1);
                state->currentMenu.items[i].text[MAX_ITEM_LENGTH - 1] = '\0';
                state->currentMenu.items[i].selectable = false;
                state->currentMenu.items[i].submenu = MENU_SETTINGS;
            }
            break;
        case MENU_PHOTOS:
            title = "Extras";
            state->currentMenu.itemCount = NUM_EXTRAS_MENU_ITEMS;
            for (uint8_t i = 0; i < state->currentMenu.itemCount; ++i) {
                strncpy(state->currentMenu.items[i].text, EXTRAS_MENU_ITEMS[i], MAX_ITEM_LENGTH - 1);
                state->currentMenu.items[i].text[MAX_ITEM_LENGTH - 1] = '\0';
                state->currentMenu.items[i].selectable = false;
                state->currentMenu.items[i].submenu = MENU_PHOTOS;
            }
            break;
        case MENU_GAMES:
            title = "Games";
            break;
        case MENU_NOW_PLAYING:
            title = "Now Playing";
            state->currentMenu.itemCount = 6;

            // Track title
            strncpy(state->currentMenu.items[0].text, state->currentTrackTitle, MAX_ITEM_LENGTH - 1);
            state->currentMenu.items[0].text[MAX_ITEM_LENGTH - 1] = '\0';
            state->currentMenu.items[0].selectable = false;
            state->currentMenu.items[0].submenu = MENU_NOW_PLAYING;

            // Artist name
            strncpy(state->currentMenu.items[1].text, state->currentArtist, MAX_ITEM_LENGTH - 1);
            state->currentMenu.items[1].text[MAX_ITEM_LENGTH - 1] = '\0';
            state->currentMenu.items[1].selectable = false;
            state->currentMenu.items[1].submenu = MENU_NOW_PLAYING;

            // Time display (current/total)
            uint16_t currentMin = state->currentTrackTime / 60;
            uint16_t currentSec = state->currentTrackTime % 60;
            uint16_t totalMin = state->totalTrackTime / 60;
            uint16_t totalSec = state->totalTrackTime % 60;
            snprintf(state->currentMenu.items[2].text, MAX_ITEM_LENGTH,
                    "%02u:%02u / %02u:%02u", currentMin, currentSec, totalMin, totalSec);
            state->currentMenu.items[2].selectable = false;
            state->currentMenu.items[2].submenu = MENU_NOW_PLAYING;

            // Play/Pause status
            strncpy(state->currentMenu.items[3].text,
                   state->isPlaying ? "Playing" : "Paused", MAX_ITEM_LENGTH - 1);
            state->currentMenu.items[3].text[MAX_ITEM_LENGTH - 1] = '\0';
            state->currentMenu.items[3].selectable = false;
            state->currentMenu.items[3].submenu = MENU_NOW_PLAYING;

            // Volume display
            snprintf(state->currentMenu.items[4].text, MAX_ITEM_LENGTH,
                    "Volume: %u%%", state->volume);
            state->currentMenu.items[4].selectable = false;
            state->currentMenu.items[4].submenu = MENU_NOW_PLAYING;

            // Instructions
            strncpy(state->currentMenu.items[5].text, "Menu=Back  Play=Pause", MAX_ITEM_LENGTH - 1);
            state->currentMenu.items[5].text[MAX_ITEM_LENGTH - 1] = '\0';
            state->currentMenu.items[5].selectable = false;
            state->currentMenu.items[5].submenu = MENU_NOW_PLAYING;
            break;
        case MENU_LIST:
            title = place->title;
            state->currentMenu.list = place->list;
            state->currentMenu.itemCount = place->list.count ? place->list.count : 1U;
            break;
    }

    strncpy(state->currentMenu.title, title, MAX_TITLE_LENGTH - 1);
    state->currentMenu.title[MAX_TITLE_LENGTH - 1] = '\0';
}

void refreshNowPlayingView(UIState* state) {
    if (!state || state->currentMenuType != MENU_NOW_PLAYING) {
        return;
    }

    // Refresh the Now Playing menu without changing navigation
    populateMenu(state, &(MenuPlace){ .type = MENU_NOW_PLAYING });
}
