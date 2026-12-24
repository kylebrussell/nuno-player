#ifndef DOCK_FILES_H
#define DOCK_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The player's card, as the ripper sees it: a FAT volume on the dock, a folder of
 * the computer in the simulator. Paths start with a slash. One of these at a time
 * is open for writing, and one more for reading. */

typedef struct DockFile DockFile;
typedef enum { FILES_UNKNOWN, FILES_SAME, FILES_DISTINCT } FileRelation;
typedef enum { FILE_UNKNOWN, FILE_MISSING, FILE_PRESENT } FileStatus;

typedef struct {
    void *context;
    DockFile *(*open)(void *context, const char *path, bool write); /* write = start a new, empty file */
    bool (*read)(DockFile *file, void *data, size_t size, size_t *got);
    bool (*write)(DockFile *file, const void *data, size_t size);
    bool (*sync)(DockFile *file);                 /* save the data and its allocation, leaving it open */
    bool (*seek)(DockFile *file, uint64_t position);
    uint64_t (*size)(DockFile *file);
    bool (*close)(DockFile *file);                /* false if something was not saved */
    DockFile *(*edit)(void *context, const char *path); /* an existing file, to change in place */
    bool (*exists)(void *context, const char *path);
    /* Only FILE_MISSING proves absence. Optional id follows a nonempty file through
     * a rename on this volume. Zero for directories, empty files and failed lookups. */
    FileStatus (*identify)(void *context, const char *path, uint64_t *id);
    /* Empties an existing file without freeing its data, which another name may still need. */
    bool (*detach)(void *context, const char *path);
    bool (*make_folder)(void *context, const char *path); /* true if it is there afterwards */
    bool (*rename)(void *context, const char *from, const char *to, bool replace);
    /* Compare existing files, including FAT aliases. A failed lookup proves neither identity nor difference. */
    FileRelation (*compare)(void *context, const char *a, const char *b);
    void (*remove)(void *context, const char *path);    /* a file, or an empty folder */
    void (*remove_folder)(void *context, const char *path); /* only an empty folder, never a file */
    uint64_t (*free_bytes)(void *context);              /* the largest number if it cannot tell */
} DockFiles;

/* Makes every folder on the way to `path`, which itself is a file. */
bool Files_MakeWayFor(const DockFiles *files, const char *path);

#endif /* DOCK_FILES_H */
