#ifndef NUNO_SIM_AUDIO_CONTROLLER_H
#define NUNO_SIM_AUDIO_CONTROLLER_H

#include <stdbool.h>
#include <stddef.h>

#include "nuno/music_catalog.h"
#include "ui_state.h"

bool SimAudio_Init(void);
/* After Settings_Load(), before the first frame. NULL uses the bundled music. */
void SimAudio_LoadLibrary(UIState *state, const char *music_path);
void SimAudio_UpdateUI(UIState *state, uint32_t now);
/* A PlayTrackHandler for the menus. */
bool SimAudio_PlayTrack(void *context, const MusicList *list, size_t row);
void SimAudio_Shutdown(void);

#endif /* NUNO_SIM_AUDIO_CONTROLLER_H */
