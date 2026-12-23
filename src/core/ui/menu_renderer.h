#ifndef MENU_RENDERER_H
#define MENU_RENDERER_H

#include "ui_state.h"

#include "nuno/rip_status.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Draws whatever the UI state says is on the screen. */

/* Forget what was on the screen before, so nothing slides in from it. */
void MenuRenderer_Init(void);
void MenuRenderer_Render(const UIState *state, uint32_t now);
/* The screen is not at rest: draw again as soon as possible. */
bool MenuRenderer_IsAnimating(void);

/* Fill the screen with a few centred lines instead. Empty ones leave a gap. */
void MenuRenderer_RenderMessage(const char *const *lines, size_t count);

/* What the disc dock says it is doing. */
void MenuRenderer_RenderRip(const UIState *state, const RipStatus *rip, uint32_t now);

#endif /* MENU_RENDERER_H */
