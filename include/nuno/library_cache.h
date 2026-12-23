#ifndef NUNO_LIBRARY_CACHE_H
#define NUNO_LIBRARY_CACHE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Somewhere outside the card to keep the finished catalog, so that an unchanged
 * card does not have every file opened again. `key` identifies the card's
 * contents; a load with any other key fails.
 */
bool LibraryCache_Load(uint32_t key, void *data, size_t capacity);
void LibraryCache_Save(uint32_t key, const void *data, size_t size);

#endif /* NUNO_LIBRARY_CACHE_H */
