#include "ui_draw.h"

#include "artwork.h"
#include "nuno/music_library.h"

#include <stdio.h>

#define VOLUME_MS 1500u /* the volume takes the place of the progress for */

static uint32_t s_song_ms; /* since when this song is on the screen */

/* The marks for shuffle and repeat, from x on or ending there. */
static void draw_modes(int x, int y, Align align) {
    static const char shuffle[] = "........#../####....##./....#..####/.....#..##./......#.#../.....#..##./....#..####/####....##./........#..";
    static const char repeat[] = ".....#...../.....##..../..######.../.#...##...#/#....#....#/#.........#/#.........#/.#.......#./..#######..";
    const int s = ui_scale();
    const int one = Display_MeasureText("1") + 2 * s;
    const bool shuffles = MusicLibrary_GetShuffle() != SHUFFLE_OFF;
    const bool repeats = MusicLibrary_GetRepeat() != REPEAT_OFF;
    const bool repeats_one = MusicLibrary_GetRepeat() == REPEAT_ONE;
    if (align == ALIGN_RIGHT) {
        x -= (shuffles ? 11 * s : 0) + (repeats ? 11 * s : 0) + (repeats_one ? one : 0) +
             (shuffles && repeats ? 5 * s : 0);
    }
    if (shuffles) {
        Display_DrawShape(shuffle, x, y, COLOR_ROLE_FOREGROUND);
        x += 16 * s;
    }
    if (repeats_one) {
        Display_DrawText("1", x, y, COLOR_ROLE_FOREGROUND);
        x += one;
    }
    if (repeats) {
        Display_DrawShape(repeat, x, y, COLOR_ROLE_FOREGROUND);
    }
}

static void draw_volume(int x, int y, int width) {
    static const char quiet[] = "...#/..##/####/####/####/..##/...#";
    static const char loud[] = "...#...#/..##....#./####.#..#/####..#.#/####.#..#/..##....#./...#...#";
    const int s = ui_scale();
    Display_DrawShape(quiet, x, y, COLOR_ROLE_FOREGROUND);
    Display_DrawShape(loud, x + width - 9 * s, y, COLOR_ROLE_FOREGROUND);
    ui_bar(x + 8 * s, y, width - 20 * s, Settings_Get(SETTING_VOLUME), 100);
}

static void draw_progress(const UIState *state, int x, int y, int width, bool times_below) {
    const PlayingTrack *track = &state->track;
    int at = state->scrubbing ? state->scrubSeconds : track->elapsed;
    ui_bar(x, y, width, at, track->total);
    if (state->view == VIEW_SCRUB || state->scrubbing) {
        ui_marker(x, y, width, at, track->total);
    }
    if (times_below) {
        char text[16];
        const int below = y + (UI_BAR_UNITS + 2) * ui_scale();
        ui_time(text, sizeof(text), (uint32_t)at);
        Display_DrawText(text, x, below, COLOR_ROLE_FOREGROUND);
        if (track->total > 0u) {
            text[0] = '-';
            ui_time(text + 1, sizeof(text) - 1u, (uint32_t)(track->total - at));
            ui_text(text, x, below, width, ALIGN_RIGHT, COLOR_ROLE_FOREGROUND);
        }
    }
}

static void draw_large_cover(const PlayingTrack *track) {
    Artwork art = Artwork_GetLarge(track->song);
    Artwork small = Artwork_Get(track->song); /* until the large one is there */
    int size = DISPLAY_HEIGHT - 2 * Display_GetMetrics()->edgeInset;
    size = (size > DISPLAY_WIDTH) ? DISPLAY_WIDTH : size;
    const DisplayImage *image = (art.state == ARTWORK_READY) ? &art.image
                              : (small.state == ARTWORK_READY) ? &small.image : NULL;
    if (image) {
        Display_FillFromImage(image);
    } else {
        Display_FillRect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, COLOR_ROLE_BLACK);
    }
    Display_DrawImage(image, (DISPLAY_WIDTH - size) / 2, (DISPLAY_HEIGHT - size) / 2, size);
}

void NowPlaying_Draw(const UIState *state, uint32_t now) {
    static size_t last_song = (size_t)-1;
    const PlayingTrack *track = &state->track;
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, margin = m->textMargin, top = m->edgeInset;
    const int width = DISPLAY_WIDTH - 2 * margin;
    const int rows = (DISPLAY_HEIGHT - 2 * top) / s; /* 110 on the iPod mini */

    if (!track->loaded) {
        last_song = (size_t)-1;
        ui_text("Nothing Playing", margin, top + 58 * s, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
        return;
    }
    if (track->song != last_song) {
        last_song = track->song;
        s_song_ms = now;
    }

    bool covers = showsCovers();
    if (covers && state->view == VIEW_COVER) {
        draw_large_cover(track);
        return;
    }
    Artwork art = { .state = ARTWORK_NONE };
    if (covers) {
        art = Artwork_Get(track->song);
    }

    char count[24];
    snprintf(count, sizeof(count), "%u of %u", track->position, track->count);

    if (art.state == ARTWORK_NONE) {
        /* As the iPod mini had it. */
        const char *const lines[] = { track->title, track->artist, track->album };
        Display_DrawText(count, margin, top + 23 * s, COLOR_ROLE_FOREGROUND);
        draw_modes(DISPLAY_WIDTH - margin, top + 23 * s, ALIGN_RIGHT);
        int y = top + (rows * 44 / 110) * s;
        for (int i = 0; i < 3; ++i, y += 14 * s) {
            ui_running_text(lines[i], margin, y, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND, now, s_song_ms);
        }
    } else {
        const DisplayImage *image = (art.state == ARTWORK_READY) ? &art.image : NULL;
        ui_running_text(track->title, margin, top + 23 * s, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND, now,
                        s_song_ms);
        if (DISPLAY_HEIGHT > DISPLAY_WIDTH) {
            const int size = (rows - 34 - 17 - 24) * s < width ? (rows - 34 - 17 - 24) * s : width;
            const int y = top + 35 * s;
            Display_DrawImage(image, (DISPLAY_WIDTH - size) / 2, y, size);
            ui_running_text(track->artist, margin, y + size + 5 * s, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND,
                            now, s_song_ms);
        } else {
            const int size = (rows - 54) * s, y = top + 34 * s;
            const int x = margin + size + 6 * s, room = DISPLAY_WIDTH - margin - x;
            Display_DrawImage(image, margin, y, size);
            ui_running_text(track->artist, x, y + 4 * s, room, ALIGN_LEFT, COLOR_ROLE_FOREGROUND, now, s_song_ms);
            ui_running_text(track->album, x, y + 18 * s, room, ALIGN_LEFT, COLOR_ROLE_FOREGROUND, now, s_song_ms);
            ui_text(count, x, y + 32 * s, room, ALIGN_LEFT, COLOR_ROLE_FOREGROUND);
            draw_modes(x, y + 46 * s, ALIGN_LEFT);
        }
    }

    const int bar_y = top + (rows - 18) * s;
    if (state->volumeMs != 0u && now - state->volumeMs < VOLUME_MS) {
        ui_moving = true; /* until it goes away */
        draw_volume(margin, bar_y, width);
    } else {
        draw_progress(state, margin, bar_y, width, true);
    }
}
