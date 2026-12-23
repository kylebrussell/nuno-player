/* The firmware's memcpy, memmove and memset, under other names. */
#include <stdio.h>
#include <string.h>

#undef memcpy /* they may be macros */
#undef memmove
#undef memset
#define memcpy  fast_memcpy
#define memmove fast_memmove
#define memset  fast_memset
#include "platform/memory.c"
#undef memcpy
#undef memmove
#undef memset
#define memcpy  __builtin_memcpy
#define memmove __builtin_memmove
#define memset  __builtin_memset

#define ROOM 160

static unsigned char s_before[ROOM], s_ours[ROOM], s_theirs[ROOM];

static int compare(const char *what, size_t to, size_t from, size_t size, const void *result) {
    if (result != s_ours + to || memcmp(s_ours, s_theirs, ROOM) != 0) {
        printf("%s of %zu bytes from %zu to %zu went wrong\n", what, size, from, to);
        return 1;
    }
    return 0;
}

int main(void) {
    int failures = 0;
    for (size_t i = 0; i < ROOM; ++i) {
        s_before[i] = (unsigned char)(i * 37u + 11u);
    }
    /* Every way to be aligned, every size, and every way to overlap. */
    for (size_t to = 0; to < 48; ++to) {
        for (size_t size = 0; size <= 80; ++size) {
            for (size_t from = 0; from < 48; ++from) {
                memcpy(s_ours, s_before, ROOM);
                memcpy(s_theirs, s_before, ROOM);
                void *result = fast_memmove(s_ours + to, s_ours + from, size);
                memmove(s_theirs + to, s_theirs + from, size);
                failures += compare("memmove", to, from, size, result);

                memcpy(s_ours, s_before, ROOM);
                memcpy(s_theirs, s_before, ROOM);
                result = fast_memcpy(s_ours + to, s_before + from, size);
                memcpy(s_theirs + to, s_before + from, size);
                failures += compare("memcpy", to, from, size, result);
            }
            memcpy(s_ours, s_before, ROOM);
            memcpy(s_theirs, s_before, ROOM);
            void *result = fast_memset(s_ours + to, 0x1a5, size);
            memset(s_theirs + to, 0x1a5, size);
            failures += compare("memset", to, 0, size, result);
        }
    }
    if (failures == 0) {
        printf("All memory tests passed\n");
    }
    return failures != 0;
}
