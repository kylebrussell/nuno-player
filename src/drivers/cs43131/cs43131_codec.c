#include "nuno/audio_codec.h"
#include "nuno/cs43131.h"

/* Maps the portable AudioCodec_* HAL onto the CS43131 driver. */

static bool s_initialised = false;

bool AudioCodec_Init(uint32_t sample_rate, uint8_t bit_depth) {
    (void)bit_depth; /* slots are always 32 bits; the transport left-justifies */

    if (!CS43131_SupportsRate(sample_rate)) {
        return false;
    }
    if (!s_initialised) {
        s_initialised = CS43131_Init(sample_rate);
        return s_initialised;
    }

    bool was_powered = CS43131_IsPoweredUp();
    if (!CS43131_PowerDown() || !CS43131_SetSampleRate(sample_rate)) {
        /* Start again from a hardware reset. */
        s_initialised = CS43131_Init(sample_rate);
    }
    return s_initialised && (!was_powered || AudioCodec_PowerUp());
}

bool AudioCodec_PowerUp(void) {
    s_initialised = s_initialised && CS43131_PowerUp();
    return s_initialised;
}

bool AudioCodec_PowerDown(void) {
    if (!s_initialised) {
        return true;
    }
    s_initialised = CS43131_PowerDown();
    return s_initialised;
}

bool AudioCodec_SetVolume(uint8_t volume_percent) {
    return CS43131_SetAttenuation(CS43131_PercentToAttenuation(volume_percent)) &&
           CS43131_SetMute(volume_percent == 0u);
}

bool AudioCodec_HasHardwareVolume(void) {
    return true;
}
