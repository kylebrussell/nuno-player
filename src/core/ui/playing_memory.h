#ifndef NUNO_PLAYING_MEMORY_H
#define NUNO_PLAYING_MEMORY_H

/*
 * Keeps the song that was playing, how far it had got, and the On-The-Go list
 * while the player is off.
 */

/* Before playback stops for good. Does nothing without any music. */
void PlayingMemory_Save(void);
/* After a scan. The song is loaded, but paused. */
void PlayingMemory_Restore(void);

#endif /* NUNO_PLAYING_MEMORY_H */
