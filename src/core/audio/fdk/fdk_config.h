/* Seen before anything else by every source of the AAC decoder: settings that it
 * has no other way to change. */
#ifndef NUNO_FDK_CONFIG_H
#define NUNO_FDK_CONFIG_H

/* The Cortex-M33 has the same DSP instructions as the M4, but the decoder has
 * never heard of it and would make do with 16-bit multiplications. */
#if defined(__ARM_ARCH_8M_MAIN__) && defined(__ARM_FEATURE_DSP) && !defined(__ARM_ARCH_7EM__)
#define __ARM_ARCH_7EM__ 1
#endif

#include "machine_type.h"

/* 32-bit output, which the decoder calculates with anyway, instead of 16-bit. */
#undef SAMPLE_BITS
#undef WAV_BITS
#undef MAXVAL_PCM
#undef MINVAL_PCM
#define SAMPLE_BITS 32
#define WAV_BITS    32
#define MAXVAL_PCM  MAXVAL_DBL
#define MINVAL_PCM  MINVAL_DBL
#define INT_PCM     LONG

#endif /* NUNO_FDK_CONFIG_H */
