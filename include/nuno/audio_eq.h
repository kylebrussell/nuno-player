#ifndef NUNO_AUDIO_EQ_H
#define NUNO_AUDIO_EQ_H

#include <stddef.h>
#include <stdint.h>

/*
 * Equaliser presets, under the names the iPod used.
 *
 * AudioBuffer runs the audio through here before the volume. Each preset lowers
 * the level by just enough that nothing it boosts can clip. Changing the preset
 * fades from one curve to the other; "Off" leaves every sample as it was.
 */

/* The menu's side, from any thread. Preset 0 is "Off". */
size_t AudioEq_Count(void);
const char *AudioEq_Name(size_t preset);   /* "" if there is no such preset */
void AudioEq_Select(size_t preset);        /* ignored if there is no such preset */
size_t AudioEq_Selected(void);

/* The producer's side: equalise interleaved stereo in place, and forget what
 * went before when a new stream starts. */
void AudioEq_Process(float *stereo, size_t frames, uint32_t sample_rate);
void AudioEq_Reset(void);

#endif /* NUNO_AUDIO_EQ_H */
