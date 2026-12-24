#include "ui_draw.h"

#include <stdio.h>
#include <string.h>

/* What the disc dock is doing, in the manner of the Now Playing screen. */

const char *RipView_Title(const RipStatus *rip) {
    switch (rip->stage) {
        case RIP_STAGE_DONE:    return rip->unread ? "CD Partly Copied" : "CD Copied";
        case RIP_STAGE_ALREADY: return "Music CD";
        case RIP_STAGE_FAILED:  return "CD Not Copied";
        default:                return "Copying CD";
    }
}

/* Centred lines, broken between words. Returns where the next one would go. */
static int draw_wrapped(const char *text, int x, int y, int width, int step, int most) {
    char line[128];
    size_t used = 0u;
    while (*text != '\0' && most > 0) {
        size_t word = strcspn(text, " ");
        size_t before = used;
        if (used > 0u && used + 1u < sizeof(line)) {
            line[used++] = ' ';
        }
        word = (word < sizeof(line) - used) ? word : sizeof(line) - used - 1u;
        memcpy(line + used, text, word);
        line[used + word] = '\0';
        if (before > 0u && Display_MeasureText(line) > width) { /* the last word goes to the next line */
            line[before] = '\0';
            ui_text(line, x, y, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
            y += step;
            --most;
            used = 0u;
            continue;
        }
        used += word;
        text += strcspn(text, " ");
        text += strspn(text, " ");
    }
    if (used > 0u && most > 0) {
        ui_text(line, x, y, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
        y += step;
    }
    return y;
}

static void draw_copying(const RipStatus *rip, uint32_t now, int x, int y, int step, int width) {
    static uint32_t since;
    static uint8_t track;
    const char *const lines[] = { rip->title, rip->artist, rip->album };
    if (rip->track != track) {
        track = rip->track;
        since = now;
    }
    for (int i = 0; i < 3; ++i, y += step) {
        ui_running_text(lines[i], x, y, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND, now, since);
    }
}

void RipView_Draw(const RipStatus *rip, uint32_t now) {
    const UiMetrics *m = Display_GetMetrics();
    const int s = m->fontScale, x = m->textMargin, top = m->edgeInset, step = 14 * s;
    const int width = DISPLAY_WIDTH - 2 * x;
    const int rows = (DISPLAY_HEIGHT - 2 * top) / s;
    const int middle = top + (rows * 44 / 110) * s;
    char text[32];

    if (rip->stage >= RIP_STAGE_DONE) {
        int y = middle;
        if (rip->album[0] != '\0') {
            y -= step;
            ui_text(rip->album, x, y, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
            ui_text(rip->artist, x, y + step, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
            y += 5 * step / 2;
        }
        if (rip->stage == RIP_STAGE_DONE) {
            if (rip->unread > 0u && rip->unread <= rip->tracks) {
                snprintf(text, sizeof(text), "%u of %u songs", rip->tracks - rip->unread, rip->tracks);
            } else {
                snprintf(text, sizeof(text), "%u %s", rip->tracks, rip->tracks == 1u ? "song" : "songs");
            }
            y = draw_wrapped(text, x, y, width, step, 1);
            if (rip->unread > 0u) { /* worse than a damaged spot, and there is no room for both */
                (void)draw_wrapped(rip->message, x, y, width, step, 3);
            } else if (rip->doubtful > 0u) {
                (void)draw_wrapped("Some of it was damaged", x, y, width, step, 2);
            }
        } else {
            (void)draw_wrapped(rip->message, x, y, width, step, 3);
        }
        return;
    }

    if (rip->stage <= RIP_STAGE_IDENTIFYING || rip->track == 0u) {
        ui_text(rip->stage == RIP_STAGE_FINISHING ? "Finishing" : "Reading the disc",
                x, middle + step, width, ALIGN_CENTER, COLOR_ROLE_FOREGROUND);
        return;
    }
    snprintf(text, sizeof(text), "%u of %u", rip->track, rip->tracks);
    Display_DrawText(text, x, top + 23 * s, COLOR_ROLE_FOREGROUND);
    if (rip->stage == RIP_STAGE_REPAIRING) {
        ui_text("Repairing", x, top + 23 * s, width, ALIGN_RIGHT, COLOR_ROLE_FOREGROUND);
    }
    draw_copying(rip, now, x, middle, step, width);

    const int bar = top + (rows - 18) * s, below = bar + (UI_BAR_UNITS + 2) * s;
    ui_bar(x, bar, width, rip->permille, 1000);
    snprintf(text, sizeof(text), "%u%%", rip->permille / 10u);
    Display_DrawText(text, x, below, COLOR_ROLE_FOREGROUND);
    if (rip->stage == RIP_STAGE_FINISHING) {
        ui_text("Finishing", x, below, width, ALIGN_RIGHT, COLOR_ROLE_FOREGROUND);
    } else if (rip->seconds_left > 0u) {
        snprintf(text, sizeof(text), "%u min left", (rip->seconds_left + 59u) / 60u);
        ui_text(text, x, below, width, ALIGN_RIGHT, COLOR_ROLE_FOREGROUND);
    }
}
