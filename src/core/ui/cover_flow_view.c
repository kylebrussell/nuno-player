#include "ui_draw.h"

#include "artwork.h"

#include <math.h>

#define FLOW_MS   90.0f /* the time constant of the covers catching up */
#define ADDED_MS  1000u
#define BESIDE    3     /* covers drawn on each side */

static float s_position; /* the album in the middle, between two while moving */

/* Where a cover stands that is `away` places from the middle. */
static DisplayCover place(float away, float size, int floor) {
    float side = (away < 0.0f) ? -1.0f : 1.0f;
    float turned = fabsf(away) < 1.0f ? fabsf(away) : 1.0f;
    float further = fabsf(away) - turned;
    float width = size * (1.0f - 0.66f * turned);
    float middle = (float)DISPLAY_WIDTH * 0.5f + side * size * (0.76f * turned + 0.26f * further);
    float near_height = size * (1.0f - 0.04f * turned), far_height = size * (1.0f - 0.26f * turned);
    int brightness = 256 - (int)(70.0f * turned + 40.0f * further);
    /* Those beside it face the middle, so their outer edge is nearer. */
    return (DisplayCover){
        .left = middle - width * 0.5f,
        .right = middle + width * 0.5f,
        .left_height = (side < 0.0f) ? near_height : far_height,
        .right_height = (side < 0.0f) ? far_height : near_height,
        .floor = floor,
        .reflection = (int)(size * 0.3f),
        .brightness = brightness > 0 ? brightness : 0,
    };
}

void CoverFlow_Draw(const UIState *state, uint32_t now, float ms, bool fresh) {
    static uint16_t last;
    static uint32_t since;
    const Menu *menu = shownMenu(state);
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, top = m->titleBarHeight, width = DISPLAY_WIDTH;
    const int bottom = DISPLAY_HEIGHT - m->edgeInset;
    const int chosen = menu->selectedIndex;

    Display_FillRect(0, 0, width, DISPLAY_HEIGHT, COLOR_ROLE_BLACK);
    if (menu->list.count == 0u) {
        ui_text(getMenuRow(menu, 0u).text, 0, (top + bottom) / 2, width, ALIGN_CENTER, COLOR_ROLE_WHITE);
        return;
    }
    if (fresh || chosen != last) {
        last = (uint16_t)chosen;
        since = now;
    }

    if (fresh) {
        s_position = (float)chosen;
    }
    if (s_position < (float)(chosen - BESIDE)) s_position = (float)(chosen - BESIDE);
    if (s_position > (float)(chosen + BESIDE)) s_position = (float)(chosen + BESIDE);
    /* In hundredths, since ui_ease() stops at whole pixels. */
    s_position = ui_ease(s_position * 100.0f, (float)(chosen * 100), ms, FLOW_MS) / 100.0f;

    /* The two lines of text, the reflection, and the cover above that. */
    const int text_y = bottom - 22 * s;
    const float size = (float)(text_y - top - 3 * s) / 1.3f;
    const int floor = top + 3 * s + (int)size;

    /* Ask for the chosen one first, then draw from the outside to the middle. */
    const int middle = (int)(s_position + 0.5f), count = menu->list.count;
    (void)Artwork_Get(MusicList_Track(&menu->list, (size_t)chosen));
    for (int i = 1; i <= BESIDE; ++i) {
        if (middle + i < count) (void)Artwork_Get(MusicList_Track(&menu->list, (size_t)(middle + i)));
        if (middle - i >= 0) (void)Artwork_Get(MusicList_Track(&menu->list, (size_t)(middle - i)));
    }
    for (int away = BESIDE; away >= 0; --away) {
        for (int side = -1; side <= 1; side += 2) {
            int album = middle + side * away;
            if (album < 0 || album >= count || (away == 0 && side > 0)) {
                continue;
            }
            Artwork art = Artwork_Get(MusicList_Track(&menu->list, (size_t)album));
            DisplayCover cover = place((float)album - s_position, size, floor);
            Display_DrawCover(art.state == ARTWORK_READY ? &art.image : NULL, &cover);
        }
    }

    MusicLibraryTrack track;
    if (MusicCatalog_GetTrack(MusicList_Track(&menu->list, (size_t)chosen), &track)) {
        ui_running_text(track.album, m->textMargin, text_y, width - 2 * m->textMargin, ALIGN_CENTER,
                        COLOR_ROLE_WHITE, now, since);
        const bool added = state->flashMs != 0u && now - state->flashMs < ADDED_MS;
        ui_moving |= added; /* until it goes away */
        ui_text(added ? "Added to On-The-Go" : track.artist, m->textMargin + 4 * s, text_y + 11 * s, width - 2 * m->textMargin - 8 * s,
                ALIGN_CENTER, COLOR_ROLE_WHITE);
    }
}
