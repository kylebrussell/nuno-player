#ifndef DOCK_FILES_H
#define DOCK_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The player's card, as the ripper sees it: a FAT volume on the dock, a folder of
 * the computer in the simulator. Paths start with a slash. One of these at a time
 * is open for writing, and one more for reading. */

typedef struct DockFile DockFile;
/* Only FILE_MISSING proves that something isn't there, as a card can fail to answer. */
typedef enum { FILE_UNKNOWN, FILE_MISSING, FILE_PRESENT } FileStatus;
typedef enum { FILES_UNKNOWN, FILES_SAME, FILES_DISTINCT } FileRelation;
typedef enum {
    MOVE_FAILED,
    MOVE_DONE,             /* now or before */
    MOVE_TAKEN,            /* something else has the new name, and both are as they were */
    MOVE_GONE,             /* there is nothing under either name */
} MoveResult;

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
    FileStatus (*look)(void *context, const char *path); /* for a file or a folder */
    /* The names in a folder, counted from 0. FILE_MISSING after the last one. */
    FileStatus (*list)(void *context, const char *folder, unsigned index, char *name, size_t room);
    /* Two files or two folders. Names can differ in case, or one can be left from an unfinished move. */
    FileRelation (*compare)(void *context, const char *a, const char *b);
    bool (*make_folder)(void *context, const char *path); /* true if it is there afterwards */
    /* A file or a folder with all that is in it. It never replaces anything. If the card is unplugged
     * during a move, both names can lead to the same data: move it again before removing either. */
    MoveResult (*move)(void *context, const char *from, const char *to);
    void (*remove)(void *context, const char *path);    /* a file, or an empty folder */
    void (*remove_folder)(void *context, const char *path); /* only an empty folder, never a file */
    uint64_t (*free_bytes)(void *context);              /* the largest number if it cannot tell */
} DockFiles;

/* Makes every folder on the way to `path`, which itself is a file. */
bool Files_MakeWayFor(const DockFiles *files, const char *path);

#endif /* DOCK_FILES_H */
