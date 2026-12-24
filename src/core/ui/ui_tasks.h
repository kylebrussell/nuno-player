#ifndef UI_TASKS_H
#define UI_TASKS_H

#include "ui_state.h"

#include <stdbool.h>
#include <stdint.h>

/* What the wheel and buttons do, and keeping the screen up to date with what is
 * playing. */

#define BUTTON_CENTER 0x01
#define BUTTON_MENU   0x02
#define BUTTON_PLAY   0x04
#define BUTTON_PREV   0x08
#define BUTTON_NEXT   0x10

/* Queue input for processUIEvents(). Every press but that of Play has to be
 * followed by a release. A direction above 0 is clockwise. */
void handleRotation(int8_t direction, uint32_t now);
void handleButtonPress(uint8_t button, uint32_t now);
void handleButtonRelease(uint8_t button, uint32_t now);

/* Forget all input so far, and any button that is down. True if there was a press or
 * a turn among it. */
bool discardInput(void);

/* Act on what has happened since the last call. True if the screen has to be
 * drawn again. Call at least ten times a second while a button is down. */
bool processUIEvents(UIState *state, uint32_t now);

/* Show the track the library is on, and how far into it playback is. True if
 * that changed anything on the screen. */
bool updateNowPlaying(UIState *state);

/* Make playback and the screen follow the settings, after loading them. */
void applySettings(void);

#endif /* UI_TASKS_H */
