#ifndef UI_STATE_H
#define UI_STATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "nuno/music_catalog.h"
#include "nuno/settings.h"
#include "nuno/track_tags.h"

/*
 * What the user is looking at: the open menus, one on top of another, and what
 * there is to say about the song that is playing. ui_tasks.c changes it in
 * response to input; menu_renderer.c draws it.
 */

#define MAX_MENU_DEPTH 10

typedef enum {
    MENU_MAIN,
    MENU_MUSIC,
    MENU_EXTRAS,
    MENU_SETTINGS,
    MENU_ABOUT,
    MENU_RESET,
    MENU_CHOICES,     /* the values of Menu.setting */
    MENU_SLIDER,      /* Menu.setting on a bar */
    MENU_LIST,        /* music from the catalog: Menu.list */
    MENU_COVER_FLOW,  /* the same for albums, by their covers */
    MENU_NOW_PLAYING,
} MenuType;

typedef struct {
    MenuType type;
    char title[TRACK_TEXT_SIZE];
    MusicList list;
    Setting setting;
    uint16_t itemCount;
    uint16_t selectedIndex;
    uint16_t scrollOffset;  /* the first row on the screen */
} Menu;

/* What choosing a row does. */
typedef enum {
    ROW_NOTHING,       /* it only tells something */
    ROW_MENU,          /* opens MenuRow.target, a MenuType */
    ROW_SETTING,       /* changes MenuRow.target, a Setting, or opens its menu */
    ROW_CHOICE,        /* sets Menu.setting to the row's number */
    ROW_LIST,          /* opens MenuRow.list */
    ROW_SONG,          /* plays it */
    ROW_SHUFFLE_SONGS,
    ROW_CLEAR_LIST,    /* empties the On-The-Go list */
    ROW_RESET,
} RowAction;

typedef struct {
    const char *text;  /* belongs to the menu or the catalog */
    char value[24];    /* shown on the right */
    RowAction action;
    int target;
    MusicList list;
    bool opens;        /* leads to another menu */
    bool checked;
} MenuRow;

/* In Now Playing, the center button goes from one to the next. */
typedef enum {
    VIEW_PROGRESS,
    VIEW_SCRUB,  /* the wheel moves through the song */
    VIEW_COVER,  /* nothing but the cover */
} PlayingView;

typedef struct {
    bool loaded;       /* there is one, playing or not */
    bool playing;
    size_t song;       /* its number in the catalog */
    char title[TRACK_TEXT_SIZE];
    char artist[TRACK_TEXT_SIZE];
    char album[TRACK_TEXT_SIZE];
    uint16_t position; /* in the queue, from 1 */
    uint16_t count;
    uint16_t elapsed;  /* seconds */
    uint16_t total;    /* 0 if not known */
} PlayingTrack;

/* Play a row of a list of songs. */
typedef bool (*PlayTrackHandler)(void *context, const MusicList *list, size_t row);

typedef struct {
    Menu menus[MAX_MENU_DEPTH];
    uint8_t depth;             /* the last one is on the screen */
    PlayingTrack track;
    PlayingView view;
    uint16_t scrubSeconds;     /* where the user has moved to, but not playback */
    bool scrubbing;            /* and that they have */

    uint8_t batteryLevel;      /* percent */
    bool charging;
    bool locked;               /* by the hold switch */

    uint32_t slides;           /* counts changes of menu that should slide */
    int slideDirection;        /* 1 for deeper, -1 for back */
    uint32_t volumeMs;         /* when the volume was last changed; 0 for never */
    uint32_t fastScrollMs;     /* when the wheel last skipped rows */
    uint32_t flashMs;          /* when the chosen row was added to On-The-Go */

    PlayTrackHandler playTrackHandler;
    void *playTrackContext;
} UIState;

void initUIState(UIState *state);
void UIState_SetPlaybackHandler(UIState *state, PlayTrackHandler handler, void *context);

Menu *currentMenu(UIState *state);
const Menu *shownMenu(const UIState *state);
MenuRow getMenuRow(const Menu *menu, uint16_t index);

void openMenu(UIState *state, MenuType type);
void openSetting(UIState *state, Setting setting); /* its choices or its slider */
void openList(UIState *state, const char *title, MusicList list);
void openCoverFlow(UIState *state);
void goBack(UIState *state);
void goToMainMenu(UIState *state);
void scrollBy(UIState *state, int rows);
/* How many rows fit below the title. */
int visibleRows(void);
/* Not on the screens of the first iPods, which had no colour. */
bool showsCovers(void);

/* A menu may have gained or lost rows. */
void refreshMenus(UIState *state);
/* The catalog was rebuilt or emptied: leave any list of music, and forget the
 * track. Playback must have stopped. */
void libraryChanged(UIState *state);

#endif /* UI_STATE_H */
