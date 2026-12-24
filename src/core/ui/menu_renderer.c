#include "menu_renderer.h"

#include "artwork.h"
#include "ui_draw.h"

#include "nuno/display.h"

#include <stdio.h>
#include <string.h>

#define SLIDE_MS        220u
#define SCROLL_MS       45.0f /* the time constant of a list catching up */
#define LETTER_MS       600u  /* the big letter stays for, after fast scrolling */
#define FLASH_MS        600u
#define FLASH_PERIOD_MS 200u

static struct {
    bool drawn;             /* there is a frame to slide away from */
    uint32_t last_ms;
    uint32_t slides;        /* the last change of menu seen */
    uint32_t slide_ms;      /* when it began */
    bool sliding;
    int direction;
    char title[TRACK_TEXT_SIZE];       /* of the menu on the screen */
    char old_title[TRACK_TEXT_SIZE];   /* and of the one before */

    float scroll;           /* where the list really is, in pixels */
    float bar;              /* and the bar behind the chosen row */
    const Menu *menu;
    uint16_t selected;
    uint32_t selected_ms;   /* since when */
} s_view;

/* --- Title bar -------------------------------------------------------- */

static void draw_battery(const UIState *state, int x, int y, uint8_t color) {
    static const char outline[] =
        "###################../#.................#../#.................#../#.................###/"
        "#.................#.#/#.................#.#/#.................###/#.................#../"
        "#.................#../###################..";
    static const char bolt[] = "....##./...##../..##.../.#####./...##../..##.../.##....";
    const int s = ui_scale();
    Display_DrawShape(outline, x, y, color);
    if (state->charging) {
        Display_DrawShape(bolt, x + 6 * s, y + 2 * s, color);
        return;
    }
    int level = (state->batteryLevel > 100u) ? 100 : state->batteryLevel;
    int width = (15 * level + 50) / 100;
    Display_FillRect(x + 2 * s, y + 2 * s, (width > 0 ? width : 1) * s, 6 * s, color);
}

/* In the middle of the screen, or as near to it as the marks on both sides allow. */
static void draw_title(const char *title, int left, int room, int y) {
    int width = Display_MeasureText(title);
    int x = (DISPLAY_WIDTH - width) / 2;
    if (x + width > left + room) {
        x = left + room - width;
    }
    if (x < left) {
        x = left;
    }
    ui_text(title, x, y, left + room - x, ALIGN_LEFT, COLOR_ROLE_TITLE_FG);
}

static void draw_title_bar(const UIState *state, int old_x, int new_x) {
    static const char playing[] = "##......./####...../######.../########./#########/########./######.../####...../##.......";
    static const char paused[] = "###..###/###..###/###..###/###..###/###..###/###..###/###..###/###..###/###..###";
    static const char lock[] = "..####../.##..##./.##..##./########/########/###..###/###..###/########/########";
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, width = DISPLAY_WIDTH, top = m->edgeInset;

    Display_FillTitleBar(0, 0, width, m->titleBarHeight - 2 * s);
    Display_FillRect(0, m->titleBarHeight - 2 * s, width, s, COLOR_ROLE_FOREGROUND);
    Display_FillRect(0, m->titleBarHeight - s, width, s, COLOR_ROLE_BACKGROUND);

    if (state->track.loaded) {
        Display_DrawShape(state->track.playing ? playing : paused, m->textMargin, top + 5 * s, COLOR_ROLE_TITLE_FG);
    }
    int side = m->textMargin + 12 * s;
    if (state->locked) {
        Display_DrawShape(lock, side, top + 5 * s, COLOR_ROLE_TITLE_FG);
    }
    int battery = width - 21 * s - m->textMargin + 2 * s;
    draw_battery(state, battery, top + 4 * s, COLOR_ROLE_TITLE_FG);

    /* Titles pass between the marks as they slide. */
    int left = state->locked ? side + 11 * s : state->track.loaded ? side : m->textMargin;
    int room = battery - 3 * s - left;
    DisplayClip before = Display_Clip(left, 0, room, m->titleBarHeight - 2 * s);
    if (s_view.sliding) {
        Display_SetOrigin(old_x, 0);
        draw_title(s_view.old_title, left, room, top + 6 * s);
        Display_SetOrigin(new_x, 0);
    }
    draw_title(s_view.title, left, room, top + 6 * s);
    Display_SetOrigin(0, 0);
    Display_Unclip(before);
}

/* --- Lists ------------------------------------------------------------ */

static void draw_row(const Menu *menu, uint16_t index, int y, int width, bool selected, uint32_t now) {
    static const char chevron[] = "###...../.###..../..###.../...###../....###./...###../..###.../.###..../###.....";
    static const char check[] = ".......##/......##./......##./.....##../##...##../.##.##.../.##.##.../..###..../...#.....";
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, margin = m->textMargin;
    const uint8_t color = selected ? COLOR_ROLE_SELECTED_FG : COLOR_ROLE_FOREGROUND;
    MenuRow row = getMenuRow(menu, index);

    int right = width - margin;
    if (row.opens) {
        right -= 7 * s;
        Display_DrawShape(chevron, right, y + 5 * s, color);
        right -= 4 * s;
    } else if (row.checked) {
        right -= 9 * s;
        Display_DrawShape(check, right, y + 5 * s, color);
        right -= 4 * s;
    } else if (row.value[0]) {
        right -= Display_MeasureText(row.value);
        Display_DrawText(row.value, right, y + 5 * s, color);
        right -= 6 * s;
    }
    if (selected) {
        ui_running_text(row.text, margin, y + 5 * s, right - margin, ALIGN_LEFT, color, now, s_view.selected_ms);
    } else {
        ui_text(row.text, margin, y + 5 * s, right - margin, ALIGN_LEFT, color);
    }
}

static void draw_scroll_bar(const Menu *menu, int top, int visible) {
    const int s = ui_scale();
    const int x = DISPLAY_WIDTH - 5 * s;
    const int height = ui_bottom(s) - top - 4 * s;
    int inside = height - 2 * s;
    int thumb = inside * visible / menu->itemCount;
    thumb = (thumb < 6 * s) ? 6 * s : thumb;
    float whole = (float)((menu->itemCount - visible) * Display_GetMetrics()->itemHeight);
    int at = (int)((float)(inside - thumb) * s_view.scroll / whole);
    Display_FillRounded(x, top + s, 4 * s, height, 1, COLOR_ROLE_FAINT);
    Display_FillRounded(x, top + 2 * s + at, 4 * s, thumb, 1, COLOR_ROLE_ACCENT);
}

static void draw_letter(const UIState *state, const Menu *menu, uint32_t now) {
    if (state->fastScrollMs == 0u || now - state->fastScrollMs >= LETTER_MS || menu->type != MENU_LIST) {
        return;
    }
    char letter[2] = { MusicList_Letter(&menu->list, menu->selectedIndex), '\0' };
    if (letter[0] == '\0') {
        return;
    }
    ui_moving = true;
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, box = 40 * s;
    int x = (DISPLAY_WIDTH - box) / 2;
    int y = m->titleBarHeight + (DISPLAY_HEIGHT - m->edgeInset - m->titleBarHeight - box) / 2;
    Display_FillRounded(x, y, box, box, 3, COLOR_ROLE_FOREGROUND);
    Display_FillRounded(x + s, y + s, box - 2 * s, box - 2 * s, 3, COLOR_ROLE_BACKGROUND);
    int letter_width = 3 * Display_MeasureText(letter);
    Display_DrawLargeText(letter, x + (box - letter_width) / 2, y + (box - 3 * m->textHeight) / 2, 3,
                          COLOR_ROLE_FOREGROUND);
}

static void draw_list(const UIState *state, const Menu *menu, uint32_t now, float ms, bool fresh) {
    const UiMetrics *m = Display_GetMetrics();
    const int height = m->itemHeight, top = m->titleBarHeight;
    const int visible = visibleRows();
    const bool bar = menu->itemCount > visible;
    const int width = DISPLAY_WIDTH - (bar ? 6 * m->fontScale - (m->textMargin - 6 * m->fontScale) : 0);

    /* Catch up with the list. After a big jump there is no use in showing all
     * the rows that go by. */
    float scroll = (float)(menu->scrollOffset * height), chosen = (float)(menu->selectedIndex * height);
    float page = (float)(visible * height);
    if (fresh) {
        s_view.scroll = scroll;
        s_view.bar = chosen;
    }
    if (s_view.scroll < scroll - page) s_view.scroll = scroll - page;
    if (s_view.scroll > scroll + page) s_view.scroll = scroll + page;
    s_view.scroll = ui_ease(s_view.scroll, scroll, ms, SCROLL_MS);
    if (s_view.bar < s_view.scroll - (float)height) s_view.bar = s_view.scroll - (float)height;
    if (s_view.bar > s_view.scroll + page) s_view.bar = s_view.scroll + page;
    s_view.bar = ui_ease(s_view.bar, chosen, ms, SCROLL_MS);

    const int offset = (int)(s_view.scroll + 0.5f);
    const int first = offset / height;
    for (int i = first; i < (int)menu->itemCount && i * height - offset < DISPLAY_HEIGHT - top; ++i) {
        draw_row(menu, (uint16_t)i, top + i * height - offset, width, false, now);
    }

    /* The bar, and the parts of the rows that it covers once more on top. */
    uint32_t since_flash = now - state->flashMs;
    bool flashing = state->flashMs != 0u && since_flash < FLASH_MS;
    ui_moving |= flashing;
    if (!flashing || since_flash % FLASH_PERIOD_MS >= FLASH_PERIOD_MS / 2u) {
        const int y = top + (int)(s_view.bar + 0.5f) - offset;
        Display_FillSelection(0, y, bar ? DISPLAY_WIDTH - 6 * m->fontScale : DISPLAY_WIDTH, height);
        DisplayClip before = Display_Clip(0, y, DISPLAY_WIDTH, height);
        for (int i = (y - top + offset) / height;
             i < (int)menu->itemCount && top + i * height - offset < y + height; ++i) {
            draw_row(menu, (uint16_t)i, top + i * height - offset, width, true, now);
        }
        Display_Unclip(before);
    }
    if (bar) {
        draw_scroll_bar(menu, top, visible);
    }
    draw_letter(state, menu, now);
}

static void draw_slider(const Menu *menu) {
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, top = m->titleBarHeight, margin = m->textMargin;
    char value[8];
    snprintf(value, sizeof(value), "%d%%", Settings_Get(menu->setting));
    ui_text(value, 0, top + 26 * s, DISPLAY_WIDTH, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
    ui_bar(margin, top + 42 * s, DISPLAY_WIDTH - 2 * margin, Settings_Get(menu->setting),
           Settings_Highest(menu->setting));
}

/* ---------------------------------------------------------------------- */

void MenuRenderer_Init(void) {
    memset(&s_view, 0, sizeof(s_view));
    ui_moving = false;
}

bool MenuRenderer_IsAnimating(void) {
    return ui_moving;
}

static void draw_content(const UIState *state, uint32_t now, float ms, bool fresh) {
    const Menu *menu = shownMenu(state);
    switch (menu->type) {
        case MENU_NOW_PLAYING:
            NowPlaying_Draw(state, now);
            break;
        case MENU_COVER_FLOW:
            CoverFlow_Draw(state, now, ms, fresh);
            break;
        case MENU_SLIDER:
            draw_slider(menu);
            break;
        default:
            draw_list(state, menu, now, ms, fresh);
            break;
    }
}

void MenuRenderer_Render(const UIState *state, uint32_t now) {
    const Menu *menu = shownMenu(state);
    float ms = (float)(now - s_view.last_ms);
    ms = (ms > 100.0f) ? 100.0f : ms;
    s_view.last_ms = now;
    ui_moving = false;

    bool moved = s_view.drawn && state->slides != s_view.slides;
    bool fresh = moved || !s_view.drawn || menu != s_view.menu;
    if (moved) {
        Display_KeepFrame();
        s_view.sliding = true;
        s_view.slide_ms = now;
        s_view.direction = state->slideDirection;
        memcpy(s_view.old_title, s_view.title, sizeof(s_view.old_title));
    }
    s_view.slides = state->slides;
    if (fresh || menu->selectedIndex != s_view.selected) {
        s_view.selected = menu->selectedIndex;
        s_view.selected_ms = now;
    }
    s_view.menu = menu;
    memcpy(s_view.title, menu->title, sizeof(s_view.title));
    s_view.drawn = true;

    int old_x = 0, new_x = 0;
    if (s_view.sliding) {
        float left = 1.0f - (float)(now - s_view.slide_ms) / (float)SLIDE_MS;
        if (left > 0.0f) {
            ui_moving = true;
            new_x = (int)((float)DISPLAY_WIDTH * left * left * left) * s_view.direction;
            old_x = new_x - DISPLAY_WIDTH * s_view.direction;
        } else {
            s_view.sliding = false;
        }
    }

    Display_Clear();
    Display_SetOrigin(new_x, 0);
    draw_content(state, now, ms, fresh);
    Display_SetOrigin(0, 0);
    if (s_view.sliding) {
        Display_DrawKeptFrame(old_x);
    }
    if (menu->type != MENU_NOW_PLAYING || state->view != VIEW_COVER) {
        draw_title_bar(state, old_x, new_x);
    }
    Display_Update();
    Artwork_EndFrame();
}

void MenuRenderer_RenderMessage(const char *const *lines, size_t count) {
    const UiMetrics *m = Display_GetMetrics();
    int step = 14 * m->fontScale;
    int height = (int)count * step - (step - m->textHeight);
    int y = (DISPLAY_HEIGHT - height) / 2;
    Display_Clear();
    for (size_t i = 0u; i < count; ++i, y += step) {
        ui_text(lines[i], m->textMargin, y, DISPLAY_WIDTH - 2 * m->textMargin, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
    }
    Display_Update();
    ui_moving = false;
    s_view.drawn = false;
}

void MenuRenderer_RenderRip(const UIState *state, const RipStatus *rip, uint32_t now) {
    ui_moving = false;
    s_view.sliding = false;
    s_view.drawn = false;
    snprintf(s_view.title, sizeof(s_view.title), "%s", RipView_Title(rip));
    Display_Clear();
    RipView_Draw(rip, now);
    draw_title_bar(state, 0, 0);
    Display_Update();
}
