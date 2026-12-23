#ifndef UI_STATE_H
#define UI_STATE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "nuno/display.h"
#include "nuno/music_catalog.h"
#include "nuno/track_tags.h"

#define MAX_MENU_ITEMS 10    /* in a fixed menu; music lists have no limit */
#define MAX_MENU_DEPTH 8
#define MAX_TITLE_LENGTH TRACK_TEXT_SIZE
#define MAX_ITEM_LENGTH 32

// Layout metrics — resolved at runtime from the active device profile so the
// same renderer adapts to each iPod generation's screen size and font scale.
#define ITEM_HEIGHT      (Display_GetMetrics()->itemHeight)
#define TEXT_HEIGHT      (Display_GetMetrics()->textHeight)
#define TEXT_MARGIN      (Display_GetMetrics()->textMargin)
#define TITLE_BAR_HEIGHT (Display_GetMetrics()->titleBarHeight)
#define EDGE_INSET       (Display_GetMetrics()->edgeInset)

// Semantic colour roles — the active profile's theme resolves these to RGBA.
// Monochrome profiles keep the original inverted-selection look; colour
// profiles get blue selection/title bars from the same call sites.
#define NORMAL_TEXT_COLOR   COLOR_ROLE_FOREGROUND
#define SELECTED_TEXT_COLOR COLOR_ROLE_SELECTED_FG
#define HIGHLIGHT_COLOR     COLOR_ROLE_SELECTED_BG
#define TITLE_TEXT_COLOR    COLOR_ROLE_TITLE_FG
#define PROGRESS_COLOR      COLOR_ROLE_ACCENT

typedef enum {
    MENU_MAIN,
    MENU_MUSIC,
    MENU_PHOTOS,     // Added
    MENU_GAMES,      // Added
    MENU_SETTINGS,
    MENU_NOW_PLAYING,
    MENU_LIST        // Music from the catalog: see Menu.list
} MenuType;

typedef struct MenuItem {
    char text[MAX_ITEM_LENGTH];
    bool selectable;
    MenuType submenu;       // Which menu to load if selected
    MusicListKind list;     // Which list, if that menu is MENU_LIST
} MenuItem;

typedef struct Menu {
    char title[MAX_TITLE_LENGTH];
    MenuItem items[MAX_MENU_ITEMS];  // Unused by MENU_LIST
    MusicList list;                  // Only used by MENU_LIST
    uint16_t itemCount;
    uint16_t selectedIndex;
    uint16_t scrollOffset;  // For scrolling when more items than can fit on screen
} Menu;

/* One row as it should be drawn. The text belongs to the menu or the catalog. */
typedef struct MenuRow {
    const char *text;
    bool selectable;
    bool opens;             // Leads to another list
} MenuRow;

/* Where the user was in a menu, to come back to. */
typedef struct MenuPlace {
    MenuType type;
    char title[MAX_TITLE_LENGTH];
    MusicList list;
    uint16_t selectedIndex;
    uint16_t scrollOffset;
} MenuPlace;

/* Play a row of a list of songs. */
typedef bool (*PlayTrackHandler)(void *context, const MusicList *list, size_t row);

typedef struct UIState {
    Menu currentMenu;
    MenuType currentMenuType;
    uint8_t batteryLevel;  // Battery percentage 0-100
    bool isPlaying;
    uint8_t volume;
    uint16_t currentTrackTime;  // in seconds
    uint16_t totalTrackTime;    // in seconds; 0 if not known
    char currentTrackTitle[MAX_TITLE_LENGTH];
    char currentArtist[MAX_TITLE_LENGTH];
    char currentAlbum[MAX_TITLE_LENGTH];
    MenuPlace navigationStack[MAX_MENU_DEPTH];  // The last one is the current menu
    uint8_t navigationDepth;
    PlayTrackHandler playTrackHandler;
    void *playTrackContext;
} UIState;

// Menu navigation functions
void initUIState(UIState* state);
void selectMenuItem(UIState* state);
void scrollUp(UIState* state);
void scrollDown(UIState* state);
void scrollBy(UIState* state, int rows);
void goBack(UIState* state);
void navigateToMenu(UIState* state, MenuType menuType);
void UIState_SetPlaybackHandler(UIState *state,
                                PlayTrackHandler handler,
                                void *context);
void refreshNowPlayingView(UIState* state);
MenuRow getMenuRow(const UIState* state, uint16_t index);
/* The catalog was rebuilt or emptied: leave any list of music, and forget the
 * track. Playback must have stopped. */
void libraryChanged(UIState* state);

#endif /* UI_STATE_H */
