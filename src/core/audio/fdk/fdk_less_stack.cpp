/*
 * Compiled in place of the AAC decoder's own aacdecoder.cpp. For the sake of a
 * coupling channel, that function takes 33 KB of stack for every packet, only to
 * conceal the packet once it has read the channel: mono and stereo files have no
 * such thing. This gives up on the packet before, at the one place in the file
 * that uses these macros, and the compiler leaves out the rest.
 */
#include "genericStds.h"

#undef C_AALLOC_SCRATCH_START
#undef C_AALLOC_SCRATCH_END
#define C_AALLOC_SCRATCH_START(name, type, count)                                                       \
    type *name = NULL;                                                                                  \
    self->frameOK = 0;                                                                                  \
    break;
#define C_AALLOC_SCRATCH_END(name, type, count)

#include "aacdecoder.cpp"
