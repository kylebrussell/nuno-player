#ifndef NUNO_SIM_AUDIO_CONTROLLER_H
#define NUNO_SIM_AUDIO_CONTROLLER_H

#include <stdbool.h>
#include <stddef.h>

#include "nuno/music_catalog.h"

bool SimAudio_Init(void);
/* A PlayTrackHandler for the menus. */
bool SimAudio_PlayTrack(void *context, const MusicList *list, size_t row);
void SimAudio_Shutdown(void);

#endif /* NUNO_SIM_AUDIO_CONTROLLER_H */
