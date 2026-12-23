#include "nuno/library_cache.h"

/* The desktop reads files fast enough to index the music at every start. */

bool LibraryCache_Load(uint32_t key, void *data, size_t capacity) {
    (void)key;
    (void)data;
    (void)capacity;
    return false;
}

void LibraryCache_Save(uint32_t key, const void *data, size_t size) {
    (void)key;
    (void)data;
    (void)size;
}
