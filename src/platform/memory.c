/*
 * memcpy, memmove and memset, in place of those in newlib-nano. Those are small
 * loops over single bytes, and with them a third of the time to decode an MP3
 * goes into copying.
 *
 * Built with -fno-tree-loop-distribute-patterns (see firmware.cmake), or else the
 * compiler would turn these loops into calls of the functions that they are in.
 */
#include <stddef.h>
#include <stdint.h>

typedef uint32_t __attribute__((may_alias)) Word;
typedef uint32_t __attribute__((may_alias, aligned(1))) LooseWord; /* the processor can read these */
typedef struct __attribute__((may_alias)) {
    uint32_t word[4];
} Block;

void *memcpy(void *restrict to, const void *restrict from, size_t size);
void *memmove(void *to, const void *from, size_t size);
void *memset(void *to, int value, size_t size);

/* From the start to the end, so `to` may overlap what is after it. */
static inline void copy_up(uint8_t *to, const uint8_t *from, size_t size) {
    if (size >= 8u) {
        for (; ((uintptr_t)to & 3u) != 0u; --size) {
            *to++ = *from++;
        }
        if (((uintptr_t)from & 3u) == 0u) {
            for (; size >= sizeof(Block); size -= sizeof(Block)) {
                const Block block = *(const Block *)(const void *)from; /* all of it first */
                *(Block *)(void *)to = block;
                to += sizeof(Block);
                from += sizeof(Block);
            }
        }
        for (; size >= 4u; size -= 4u) {
            *(Word *)(void *)to = *(const LooseWord *)(const void *)from;
            to += 4;
            from += 4;
        }
    }
    for (; size > 0u; --size) {
        *to++ = *from++;
    }
}

void *memcpy(void *restrict to, const void *restrict from, size_t size) {
    copy_up(to, from, size);
    return to;
}

void *memmove(void *to, const void *from, size_t size) {
    uint8_t *target = to;
    const uint8_t *source = from;
    if ((uintptr_t)target - (uintptr_t)source >= size) {
        copy_up(target, source, size);
        return to;
    }
    if ((((uintptr_t)target | (uintptr_t)source) & 3u) == 0u) {
        for (; (size & 3u) != 0u; --size) {
            target[size - 1u] = source[size - 1u];
        }
        for (; size > 0u; size -= 4u) {
            *(Word *)(void *)(target + size - 4u) = *(const Word *)(const void *)(source + size - 4u);
        }
    }
    for (; size > 0u; --size) {
        target[size - 1u] = source[size - 1u];
    }
    return to;
}

void *memset(void *to, int value, size_t size) {
    uint8_t *target = to;
    if (size >= 8u) {
        const uint32_t word = (uint8_t)value * 0x01010101u;
        const Block block = { { word, word, word, word } };
        for (; ((uintptr_t)target & 3u) != 0u; --size) {
            *target++ = (uint8_t)value;
        }
        for (; size >= sizeof(Block); size -= sizeof(Block)) {
            *(Block *)(void *)target = block;
            target += sizeof(Block);
        }
        for (; size >= 4u; size -= 4u) {
            *(Word *)(void *)target = word;
            target += 4;
        }
    }
    for (; size > 0u; --size) {
        *target++ = (uint8_t)value;
    }
    return to;
}
