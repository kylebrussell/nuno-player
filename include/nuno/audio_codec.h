#ifndef NUNO_AUDIO_CODEC_H
#define NUNO_AUDIO_CODEC_H

#include <stdbool.h>
#include <stdint.h>

/* Configure for a sample rate. If the codec was powered up it is powered up
 * again before returning, so this is safe to call mid-stream. */
bool AudioCodec_Init(uint32_t sample_rate, uint8_t bit_depth);
bool AudioCodec_PowerUp(void);
bool AudioCodec_PowerDown(void);
bool AudioCodec_SetVolume(uint8_t volume_percent);

/* True when AudioCodec_SetVolume() really attenuates the output. The pipeline
 * then leaves the PCM at full scale, so quiet listening keeps all 16 bits
 * instead of losing them to software gain. */
bool AudioCodec_HasHardwareVolume(void);

#endif /* NUNO_AUDIO_CODEC_H */
