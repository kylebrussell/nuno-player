/*
 * Compiled in place of the AAC decoder's own aac_ram.cpp, which reserves work
 * space for eight channels: 294 KB of it. aac_codec.c only lets one or two
 * through. The fifth is for the output, there twice over, and in packets of up to
 * 4096 frames; ours are of 2048. The decoder learns the sizes from here too, and
 * checks against them.
 */
#include "aac_ram.h"

#define ROOM_WorkBufferCore1(count) (count)
#define ROOM_WorkBufferCore2(count) ((count) / 4)
#define ROOM_WorkBufferCore5(count) ((count) / 16)
#define ROOM_WorkBufferCore6(count) (count)

#undef C_ALLOC_MEM_OVERLAY
#define C_ALLOC_MEM_OVERLAY(name, type, count, section, tag) \
    C_AALLOC_MEM_L(name, type, ROOM_##name(count), section)

#include "aac_ram.cpp"
