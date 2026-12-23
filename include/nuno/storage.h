#ifndef NUNO_STORAGE_H
#define NUNO_STORAGE_H

#include <stdbool.h>
#include <stddef.h>

/*
 * A few small things that outlast a power-off. Each has its own place, which
 * holds the last complete copy that was saved: losing power while saving leaves
 * the one before.
 */

typedef enum {
    STORAGE_SETTINGS,
    STORAGE_PLAYING,  /* what was playing, and the On-The-Go list */
    STORAGE_COUNT
} StoragePlace;

#define STORAGE_MAX_BYTES 4096u

/* False unless something of exactly this size was saved there. */
bool Storage_Load(StoragePlace place, void *data, size_t size);
bool Storage_Save(StoragePlace place, const void *data, size_t size);

#endif /* NUNO_STORAGE_H */
