#include "ui_draw.h"

#include "nuno/latin.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#define RUN_WAIT_MS   1500u
#define RUN_SPEED     30u  /* units per second */
#define RUN_GAP       20   /* units between the end and the next start */

bool ui_moving;

int ui_scale(void) {
    return Display_GetMetrics()->fontScale;
}

int ui_bottom(int from_side) {
    int radius = Display_GetActiveProfile()->screen.cornerRadius;
    int hidden = Display_GetMetrics()->edgeInset;
    if (from_side < radius) {
        float r = (float)radius, d = (float)(radius - from_side);
        int cut = (int)ceilf(r - sqrtf(r * r - d * d));
        hidden = (cut > hidden) ? cut : hidden;
    }
    return DISPLAY_HEIGHT - hidden;
}

float ui_ease(float value, float target, float ms, float time) {
    float left = (target - value) * expf(-ms / time);
    if (fabsf(left) < 0.4f) {
        return target;
    }
    ui_moving = true;
    return target - left;
}

/* --- Text ------------------------------------------------------------- */

static int aligned(int x, int width, int text_width, Align align) {
    return (align == ALIGN_LEFT) ? x
         : (align == ALIGN_RIGHT) ? x + width - text_width
                                  : x + (width - text_width) / 2;
}

void ui_text(const char *text, int x, int y, int width, Align align, uint8_t color) {
    char cut[TRACK_TEXT_SIZE + 4u];
    int text_width = Display_MeasureText(text);
    if (text_width > width) {
        const int gap = ui_scale();
        const int room = width - Display_MeasureText("...") - gap;
        size_t length = 0u;
        text_width = 0;
        for (const char *next = text; *next && length + 8u < sizeof(cut);) {
            const char *start = next;
            (void)Latin_Next(&next);
            size_t bytes = (size_t)(next - start);
            memcpy(cut + length, start, bytes);
            cut[length + bytes] = '\0';
            text_width += Display_MeasureText(cut + length) + gap;
            if (text_width > room) {
                break;
            }
            length += bytes;
        }
        while (length > 0u && cut[length - 1u] == ' ') {
            length--;
        }
        memcpy(cut + length, "...", 4u);
        text = cut;
        text_width = Display_MeasureText(cut);
    }
    Display_DrawText(text, aligned(x, width, text_width, align), y, color);
}

void ui_running_text(const char *text, int x, int y, int width, Align align, uint8_t color,
                     uint32_t now, uint32_t since) {
    int text_width = Display_MeasureText(text);
    if (text_width <= width) {
        Display_DrawText(text, aligned(x, width, text_width, align), y, color);
        return;
    }
    ui_moving = true;
    const uint32_t speed = RUN_SPEED * (uint32_t)ui_scale();
    const int round = text_width + RUN_GAP * ui_scale();
    const uint32_t round_ms = RUN_WAIT_MS + (uint32_t)round * 1000u / speed;
    uint32_t at = (now - since) % round_ms;
    int moved = (at > RUN_WAIT_MS) ? (int)((at - RUN_WAIT_MS) * speed / 1000u) : 0;
    /* Room for accents above and tails below. */
    DisplayClip before = Display_Clip(x, y - 4 * ui_scale(), width, 16 * ui_scale());
    Display_DrawText(text, x - moved, y, color);
    Display_DrawText(text, x - moved + round, y, color);
    Display_Unclip(before);
}

void ui_time(char *out, size_t size, uint32_t seconds) {
    unsigned h = (unsigned)(seconds / 3600u), m = (unsigned)(seconds / 60u % 60u), s = (unsigned)(seconds % 60u);
    if (h > 0u) {
        snprintf(out, size, "%u:%02u:%02u", h, m, s);
    } else {
        snprintf(out, size, "%u:%02u", m, s);
    }
}

/* --- Bars ------------------------------------------------------------- */

void ui_bar(int x, int y, int width, int value, int highest) {
    const int s = ui_scale();
    Display_FillRounded(x, y, width, UI_BAR_UNITS * s, 2, COLOR_ROLE_FOREGROUND);
    Display_FillRounded(x + s, y + s, width - 2 * s, (UI_BAR_UNITS - 2) * s, 1, COLOR_ROLE_BACKGROUND);
    int room = width - 4 * s;
    int filled = (highest > 0) ? room * value / highest : 0;
    Display_FillRect(x + 2 * s, y + 2 * s, filled < room ? filled : room, (UI_BAR_UNITS - 4) * s,
                     COLOR_ROLE_ACCENT);
}

void ui_marker(int x, int y, int width, int value, int highest) {
    static const char outer[] = "....#..../...###.../..#####../.#######./#########/.#######./..#####../...###.../....#....";
    static const char inner[] = "....#..../...###.../..#####../...###.../....#....";
    const int s = ui_scale();
    int room = width - 4 * s;
    int middle = x + 2 * s + ((highest > 0) ? room * value / highest : 0);
    Display_DrawShape(outer, middle - 4 * s, y - s, COLOR_ROLE_FOREGROUND);
    Display_DrawShape(inner, middle - 4 * s, y + s, COLOR_ROLE_SELECTED_FG);
}
