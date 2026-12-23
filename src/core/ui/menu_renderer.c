#include "menu_renderer.h"
#include "ui_state.h"
#include "menu_items.h"

#include <math.h>
#include <string.h>
#include <stdio.h>

// Animation constants
#define SCROLL_ANIMATION_DURATION_MS 150
#define TRANSITION_ANIMATION_DURATION_MS 200
#define PROGRESS_BAR_HEIGHT 2
#define PROGRESS_BAR_MARGIN_X 8
#define BATTERY_ICON_WIDTH 15
#define BATTERY_ICON_HEIGHT 8

typedef struct {
    float currentScrollOffset;
    float startScrollOffset;
    float targetScrollOffset;
    uint32_t animationStartTime;
    bool isAnimating;
} ScrollState;

typedef struct {
    float progress;
    uint32_t startTime;
    MenuType fromMenu;
    MenuType toMenu;
    bool isActive;
} TransitionState;

static ScrollState scrollState = {0};
static TransitionState transitionState = {0};

// Helper function for smooth easing
static float easeOutQuad(float t) {
    return t * (2.0f - t);
}

static void updateScrollAnimation(uint32_t currentTime) {
    if (!scrollState.isAnimating) {
        return;
    }

    float elapsed = (float)(currentTime - scrollState.animationStartTime) / SCROLL_ANIMATION_DURATION_MS;
    if (elapsed >= 1.0f) {
        scrollState.currentScrollOffset = scrollState.targetScrollOffset;
        scrollState.isAnimating = false;
        return;
    }

    float progress = easeOutQuad(elapsed);
    scrollState.currentScrollOffset = scrollState.startScrollOffset +
        (scrollState.targetScrollOffset - scrollState.startScrollOffset) * progress;
}

bool MenuRenderer_Init(void) {
    memset(&scrollState, 0, sizeof(scrollState));
    memset(&transitionState, 0, sizeof(transitionState));
    return true;
}

void MenuRenderer_StartScroll(float targetOffset, uint32_t currentTime) {
    if (fabsf(scrollState.currentScrollOffset - targetOffset) < 0.5f) {
        scrollState.currentScrollOffset = targetOffset;
        scrollState.isAnimating = false;
        return;
    }

    scrollState.animationStartTime = currentTime;
    scrollState.startScrollOffset = scrollState.currentScrollOffset;
    scrollState.targetScrollOffset = targetOffset;
    scrollState.isAnimating = true;
}

void MenuRenderer_StartTransition(MenuType from, MenuType to, uint32_t currentTime) {
    transitionState.startTime = currentTime;
    transitionState.fromMenu = from;
    transitionState.toMenu = to;
    transitionState.progress = 0.0f;
    transitionState.isActive = (from != to);
}

/* Rounded glass hides the corners, so content near the top and bottom edges
 * moves in. Square screens keep their original layout. */
static bool hasRoundedCorners(void) {
    return Display_GetActiveProfile()->screen.cornerRadius > 0;
}

/* Draw text no wider than maxWidth, ending in ".." when it has to be cut. */
static void drawTextFitted(const char *text, int x, int y, int maxWidth, uint8_t color) {
    char fitted[MAX_TITLE_LENGTH];
    strncpy(fitted, text, sizeof(fitted) - 1);
    fitted[sizeof(fitted) - 1] = '\0';
    if (Display_MeasureText(fitted) > maxWidth) {
        size_t length = strlen(fitted);
        int limit = maxWidth - Display_MeasureText("..");
        while (length > 0 && Display_MeasureText(fitted) > limit) {
            fitted[--length] = '\0';
        }
        if (length + 2 < sizeof(fitted)) {
            strcat(fitted, "..");
        }
    }
    Display_DrawText(fitted, x, y, color);
}

static void drawTextCentered(const char *text, int y, uint8_t color) {
    int available = DISPLAY_WIDTH - 2 * TEXT_MARGIN;
    int width = Display_MeasureText(text);
    int x = (width < available) ? (DISPLAY_WIDTH - width) / 2 : TEXT_MARGIN;
    drawTextFitted(text, x, y, available, color);
}

static void renderMenuItem(const MenuRow* item, int y, bool selected) {
    if (selected) {
        Display_FillSelection(0, y, DISPLAY_WIDTH, ITEM_HEIGHT);
    }

    uint8_t fg = selected ? SELECTED_TEXT_COLOR : NORMAL_TEXT_COLOR;
    int textY = y + (ITEM_HEIGHT - TEXT_HEIGHT) / 2;
    int textWidth = DISPLAY_WIDTH - 2 * TEXT_MARGIN;

    /* Right-aligned drill-in chevron, like the iPod's submenu indicator. */
    if (item->opens) {
        int chevW = Display_MeasureText(">");
        Display_DrawText(">", DISPLAY_WIDTH - chevW - TEXT_MARGIN, textY, fg);
        textWidth -= chevW;
    }
    drawTextFitted(item->text, TEXT_MARGIN, textY, textWidth, fg);
}

static int batteryLeft(void) {
    int s = Display_GetMetrics()->fontScale;
    return DISPLAY_WIDTH - BATTERY_ICON_WIDTH * s - (hasRoundedCorners() ? TEXT_MARGIN + 2 * s : 5);
}

/* The title, centred in the part of its bar that shows, short of the battery. */
static void drawTitle(const char *title) {
    drawTextFitted(title, TEXT_MARGIN, (EDGE_INSET + TITLE_BAR_HEIGHT - TEXT_HEIGHT) / 2,
                   batteryLeft() - TEXT_MARGIN - 4 * Display_GetMetrics()->fontScale, TITLE_TEXT_COLOR);
}

static void renderBatteryIndicator(uint8_t percentage) {
    int s = Display_GetMetrics()->fontScale;
    int width = BATTERY_ICON_WIDTH * s;
    int height = BATTERY_ICON_HEIGHT * s;
    int batteryX = batteryLeft();
    int batteryY = hasRoundedCorners() ? (EDGE_INSET + TITLE_BAR_HEIGHT - height) / 2 : 2;

    // Battery outline (more iPod mini-like with rounded corners effect)
    Display_DrawRect(batteryX, batteryY, width, height, NORMAL_TEXT_COLOR);

    // Battery tip (small rectangle on the right)
    Display_FillRect(batteryX + width, batteryY + 2 * s, 2 * s, height - 4 * s, NORMAL_TEXT_COLOR);

    // Battery fill level
    int fillWidth = (int)((float)percentage / 100.0f * (width - 4 * s));
    if (fillWidth < 0) {
        fillWidth = 0;
    }
    if (fillWidth > 0) {
        Display_FillRect(batteryX + 2 * s, batteryY + 2 * s, fillWidth, height - 4 * s, NORMAL_TEXT_COLOR);
    }
}

static void formatTime(char *out, size_t size, const char *sign, uint16_t seconds) {
    unsigned hours = seconds / 3600U;
    unsigned minutes = seconds / 60U % 60U;
    if (hours > 0) {
        snprintf(out, size, "%s%u:%02u:%02u", sign, hours, minutes, seconds % 60U);
    } else {
        snprintf(out, size, "%s%u:%02u", sign, minutes, seconds % 60U);
    }
}

/* The font has no transport symbols, so draw them. Seven font pixels tall. */
static void drawPlayState(bool playing, int centerX, int y) {
    int s = Display_GetMetrics()->fontScale;
    if (playing) {
        for (int row = 0; row < 7; ++row) {
            int width = (row < 4) ? row + 1 : 7 - row;
            Display_FillRect(centerX - 2 * s, y + row * s, width * s, s, NORMAL_TEXT_COLOR);
        }
    } else {
        Display_FillRect(centerX - 3 * s, y, 2 * s, 7 * s, NORMAL_TEXT_COLOR);
        Display_FillRect(centerX + s, y, 2 * s, 7 * s, NORMAL_TEXT_COLOR);
    }
}

static void renderNowPlayingView(const UIState* state) {
    // Clear background
    Display_FillRect(0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, 0);

    // Draw title bar
    Display_FillTitleBar(0, 0, DISPLAY_WIDTH, TITLE_BAR_HEIGHT);
    drawTitle("Now Playing");

    // Battery indicator
    renderBatteryIndicator(state->batteryLevel);

    // Track title (centered, prominent display - iPod mini style)
    const char* trackTitle = state->currentTrackTitle;
    if (strlen(trackTitle) == 0) {
        trackTitle = "Unknown Track";
    }

    int titleY = TITLE_BAR_HEIGHT + DISPLAY_HEIGHT / 6; // proportional to screen

    drawTextCentered(trackTitle, titleY, NORMAL_TEXT_COLOR);

    // Artist name (centered, below track title)
    const char* artist = state->currentArtist;

    int scale = Display_GetMetrics()->fontScale;
    int artistY = titleY + TEXT_HEIGHT + 6 * scale;

    drawTextCentered(artist, artistY, NORMAL_TEXT_COLOR);

    int playStateSpace = 12 * scale;

    // Progress bar and timestamps near the bottom, like iPod mini
    int barHeight = PROGRESS_BAR_HEIGHT * scale;
    int timeY = DISPLAY_HEIGHT - EDGE_INSET - TEXT_HEIGHT - (hasRoundedCorners() ? 8 : 2);
    int progressBarY = timeY - (barHeight + 6 * scale);

    // Album name, on screens with room for it above the play symbol
    int albumY = artistY + TEXT_HEIGHT + 6 * scale;
    if (albumY + TEXT_HEIGHT + playStateSpace <= progressBarY) {
        drawTextCentered(state->currentAlbum, albumY, NORMAL_TEXT_COLOR);
    }

    int barX = hasRoundedCorners() ? TEXT_MARGIN : PROGRESS_BAR_MARGIN_X;
    int barW = DISPLAY_WIDTH - (barX * 2);
    if (barW < 0) barW = 0;
    if (state->totalTrackTime > 0) {
        // Background band
        Display_FillRect(barX, progressBarY - 1, barW, barHeight + 2, 0);

        // Fill width based on progress
        int progressWidth = (int)((float)state->currentTrackTime / state->totalTrackTime * barW);
        if (progressWidth < 0) {
            progressWidth = 0;
        } else if (progressWidth > barW) {
            progressWidth = barW;
        }
        Display_FillRect(barX, progressBarY, progressWidth, barHeight, NORMAL_TEXT_COLOR);

        // Border
        Display_DrawRect(barX, progressBarY - 1, barW, barHeight + 2, NORMAL_TEXT_COLOR);
    }

    // Time display flanking the bar (elapsed left, remaining right)
    char timeText[12];
    formatTime(timeText, sizeof(timeText), "", state->currentTrackTime);
    Display_DrawText(timeText, TEXT_MARGIN, timeY, NORMAL_TEXT_COLOR);

    if (state->totalTrackTime > 0) {
        uint16_t remaining = state->totalTrackTime > state->currentTrackTime
            ? (uint16_t)(state->totalTrackTime - state->currentTrackTime)
            : 0;
        formatTime(timeText, sizeof(timeText), "-", remaining);
        int x = DISPLAY_WIDTH - Display_MeasureText(timeText) - TEXT_MARGIN;
        Display_DrawText(timeText, x > 0 ? x : 0, timeY, NORMAL_TEXT_COLOR);
    }

    // Play/Pause indicator (position above the bar to avoid bottom overlap)
    int playStateY = progressBarY - 10 * scale;
    if (playStateY < TITLE_BAR_HEIGHT + 2) playStateY = TITLE_BAR_HEIGHT + 2;
    drawPlayState(state->isPlaying, DISPLAY_WIDTH / 2, playStateY);

    // Bottom instructions removed for cleaner iPod mini look
}

bool MenuRenderer_IsAnimating(void) {
    return scrollState.isAnimating || transitionState.isActive;
}

void MenuRenderer_SetBrightness(uint8_t brightness) {
    (void)brightness;
}

void MenuRenderer_RenderMessage(const char *const *lines, size_t count) {
    int pitch = TEXT_HEIGHT + 6 * Display_GetMetrics()->fontScale;
    int y = (DISPLAY_HEIGHT - (int)count * pitch + pitch - TEXT_HEIGHT) / 2;
    Display_Clear();
    for (size_t i = 0; i < count; ++i) {
        drawTextCentered(lines[i], y + (int)i * pitch, NORMAL_TEXT_COLOR);
    }
    Display_Update();
}

void MenuRenderer_FinishAnimations(void) {
    scrollState.currentScrollOffset = scrollState.targetScrollOffset;
    scrollState.isAnimating = false;
    transitionState.isActive = false;
}

void MenuRenderer_Render(const UIState* state, uint32_t currentTime) {
    if (!state) {
        return;
    }

    float targetOffset = (float)(state->currentMenu.scrollOffset * ITEM_HEIGHT);
    if (!scrollState.isAnimating) {
        scrollState.currentScrollOffset = targetOffset;
    } else if (fabsf(scrollState.targetScrollOffset - targetOffset) > 0.1f) {
        scrollState.startScrollOffset = scrollState.currentScrollOffset;
        scrollState.targetScrollOffset = targetOffset;
        scrollState.animationStartTime = currentTime;
    }

    updateScrollAnimation(currentTime);

    Display_Clear();

    // Special rendering for Now Playing view
    if (state->currentMenuType == MENU_NOW_PLAYING) {
        renderNowPlayingView(state);
    } else {
        // Standard menu rendering
        int offset = (int)scrollState.currentScrollOffset;
        for (int i = offset / ITEM_HEIGHT; i < state->currentMenu.itemCount; ++i) {
            int y = TITLE_BAR_HEIGHT + i * ITEM_HEIGHT - offset;
            if (y >= DISPLAY_HEIGHT - EDGE_INSET) {
                break;
            }
            MenuRow row = getMenuRow(state, (uint16_t)i);
            renderMenuItem(&row, y, i == state->currentMenu.selectedIndex);
        }

        Display_FillTitleBar(0, 0, DISPLAY_WIDTH, TITLE_BAR_HEIGHT);
        drawTitle(state->currentMenu.title);
        renderBatteryIndicator(state->batteryLevel);
    }

    Display_Update();
}
