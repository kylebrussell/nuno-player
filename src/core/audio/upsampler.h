#ifndef NUNO_UPSAMPLER_H
#define NUNO_UPSAMPLER_H

#include <stddef.h>
#include <stdint.h>

/* Podcasts and audiobooks come at rates the DAC cannot run, such as 22.05 kHz.
 * They play at a whole multiple, with a short filter to keep the images of the
 * audio above the original range out. */

/* The factor that takes `rate` to one the DAC runs: 1 if it already is one, 0 if
 * no factor up to 8 does it. */
unsigned Upsampler_Factor(uint32_t rate);

typedef struct Upsampler Upsampler;

/* Where the original audio comes from: like a backend's read(). */
typedef size_t (*UpsamplerSource)(void *context, float *buffer, size_t frames);

Upsampler *Upsampler_Create(unsigned factor, unsigned channels);
void Upsampler_Destroy(Upsampler *upsampler);

size_t Upsampler_Read(Upsampler *upsampler, UpsamplerSource source, void *context,
                      float *buffer, size_t frames);

/* Continue at output frame `frame`. Returns the source frame to supply next. */
uint64_t Upsampler_Seek(Upsampler *upsampler, uint64_t frame);

#endif /* NUNO_UPSAMPLER_H */
